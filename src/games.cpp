#include "games.h"

#include <shlwapi.h>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <map>
#include <mutex>

#include "util.h"

namespace games {

const std::vector<Profile>& Profiles() {
    static const std::vector<Profile> p = {
        {"cod4", L"Call of Duty 4 Online", L"CoD4*.exe", "cod4-online", "game", "cod4online", L"--play",
         L"--play +connect_lobby {lobby}", L"",
         L"Opent de launcher van CoD4: kies daar SERVERS en dan HOST.",
         L"Call of Duty 4 - Modern Warfare\\logs;Call of Duty 4 - Modern Warfare\\main",
         L"Call of Duty 4 - Modern Warfare\\mod-version.txt"},
        {"cod2", L"Call of Duty 2 Online", L"CoD2*.exe", "cod2-online", "game", "cod2online", L"",
         L"+connect_lobby {lobby}", L"", L"Opent de launcher van CoD2: host daar een server.",
         L"CoD2-Online\\logs;CoD2-Online;CoD2-Online\\main", nullptr, nullptr,
         L"--detect-only"},
        {"deathrally", L"Death Rally", L"DeathRally*.exe", "death-rally-online", "game", "death-rally-online",
         L"-nolauncher", L"+connect_lobby {lobby}", L"-nolauncher",
         L"Start Death Rally: kies Multiplayer en host daar.", L"Death Rally;Death Rally\\update", nullptr,
         L"Death Rally\\update"},
        {"generals", L"Generals Zero Hour Online", L"generals*.exe", "generals-zero-hour-online", "gzh_room", "1",
         L"-nolauncher", L"-steamJoin {account}", L"",
         L"Start Generals: kies Multiplayer, Online en maak een game aan.",
         L"Command and Conquer Generals Zero Hour;Command and Conquer Generals Zero Hour\\Logs", nullptr,
         L"Command and Conquer Generals Zero Hour\\update"},
        {"gta2", L"GTA2 Online", L"GTA2*.exe", "gta2-online", "game", "gta2-online", L"", L"+connect_lobby {lobby}",
         L"", L"Start GTA2: kies Network game en host een game.", L"GTA2;GTA2\\update", nullptr, L"GTA2\\update"},
        {"fifa98", L"FIFA 98 Online", L"FIFA98*.exe", "fifa98-online", "game", "fifa98", L"",
         L"+connect_lobby {lobby}", L"", L"Start FIFA 98: host een netwerkwedstrijd.", L"@"},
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
