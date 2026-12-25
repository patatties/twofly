#include "mac.h"

#include <ctime>
#include <map>
#include <sstream>

#include "util.h"

namespace mac {
namespace {

std::wstring EnvW(const wchar_t* name) {
    wchar_t buf[MAX_PATH * 2];
    DWORD n = GetEnvironmentVariableW(name, buf, MAX_PATH * 2);
    return n && n < MAX_PATH * 2 ? std::wstring(buf, n) : std::wstring();
}

std::wstring Dir() {
    std::wstring d = EnvW(L"TWOFLY_MAC_DIR");
    while (!d.empty() && (d.back() == L'\\' || d.back() == L'/')) d.pop_back();
    return d;
}

std::string Trim(std::string s) {
    while (!s.empty() && (s.back() == '\r' || s.back() == ' ' || s.back() == '\t' || s.back() == '\n')) s.pop_back();
    size_t a = 0;
    while (a < s.size() && (s[a] == ' ' || s[a] == '\t')) ++a;
    return s.substr(a);
}

bool Yes(const std::map<std::string, std::string>& kv, const std::string& k) {
    auto it = kv.find(k);
    return it != kv.end() && Trim(it->second) == "yes";
}

std::string Get(const std::map<std::string, std::string>& kv, const std::string& k, const char* def = "") {
    auto it = kv.find(k);
    return it == kv.end() ? std::string(def) : Trim(it->second);
}

std::vector<std::string> Split(const std::string& s, char sep) {
    std::vector<std::string> out;
    std::string cur;
    for (char c : s) {
        if (c == sep) out.push_back(cur), cur.clear();
        else cur += c;
    }
    out.push_back(cur);
    return out;
}

// Characters that would break a path: ids come from our own counter, items from the file.
bool SafeWord(const std::string& s) {
    if (s.empty()) return false;
    for (char c : s)
        if (!(isalnum((unsigned char)c) || c == '_' || c == '-' || c == '.')) return false;
    return true;
}

}  // namespace

std::string GamesFolder() {
    const std::string log = util::ReadFile(EnvW(L"TWOFLY_MAC_LOGS") + L"/launcher.log"), key = " games folder: ";
    const size_t start = log.rfind(" start: TwoFly.app "), at = log.find(key, start);
    if (start == std::string::npos) return {};
    return at == std::string::npos ? "~/Games/TwoFly" : Trim(log.substr(at + key.size(), log.find('\n', at) - at - key.size()));
}

bool Enabled() { return EnvW(L"TWOFLY_MAC") == L"1"; }

Snapshot Load() {
    Snapshot s;
    const std::wstring dir = Dir();
    if (dir.empty()) {
        s.error = "TWOFLY_MAC_DIR is not set";
        return s;
    }
    // the helper's heartbeat: unix seconds, written every ~2 s
    const std::string beat = Trim(util::ReadFile(dir + L"\\watcher.alive"));
    if (!beat.empty()) {
        const long long t = atoll(beat.c_str());
        const long long now = (long long)time(nullptr);
        s.alive = t > 0 && now - t <= 10;
    }
    s.raw = util::ReadFile(dir + L"\\status.txt");
    if (s.raw.empty()) {
        s.error = "The macOS helper has not written status.txt yet";
        return s;
    }
    std::map<std::string, std::string> kv;
    std::istringstream in(s.raw);
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        kv[line.substr(0, eq)] = line.substr(eq + 1);
    }
    if (!kv.count("items")) {
        s.error = "status.txt is not readable";
        return s;
    }
    s.ok = true;
    s.steamReady = Yes(kv, "steam_ready");
    for (const auto& id : Split(Get(kv, "items"), ',')) {
        const std::string name = Trim(id);
        if (name.empty()) continue;
        Item it;
        const std::string p = name + ".";
        it.id = name;
        it.title = Get(kv, p + "title", name.c_str());
        it.detail = Get(kv, p + "detail");
        it.status = Get(kv, p + "status", "missing");
        it.statusText = Get(kv, p + "status_text", it.status.c_str());
        it.existedBefore = Get(kv, p + "existed_before", "unknown");
        it.installedByUs = Get(kv, p + "installed_by_us", "no");
        it.canInstall = Yes(kv, p + "can_install");
        it.canUndo = Yes(kv, p + "can_undo");
        if (!Get(kv, p + "install_label").empty()) it.installLabel = Get(kv, p + "install_label");
        if (!Get(kv, p + "undo_label").empty()) it.undoLabel = Get(kv, p + "undo_label");
        it.undoConfirm = Get(kv, p + "undo_confirm");
        it.reason = Get(kv, p + "reason");
        it.attention = Yes(kv, p + "attention");
        s.attention = s.attention || it.attention;
        s.items.push_back(std::move(it));
    }
    return s;
}

std::string ReminderFor(const Snapshot& s) {
    if (!Enabled() || !s.ok || s.steamReady) return "";
    return "Steam lobbies need Windows Steam on this Mac (see the MAC tab). LAN and direct IP work without it.";
}

std::string Reminder() { return ReminderFor(Load()); }

std::string Send(const std::string& line) {
    const std::wstring dir = Dir();
    if (dir.empty()) return "";
    static LONG seq = 0;
    const std::string id = std::to_string(GetCurrentProcessId()) + "-" + std::to_string(GetTickCount64()) + "-" +
                           std::to_string(InterlockedIncrement(&seq));
    const std::wstring reqDir = dir + L"\\requests";
    CreateDirectoryW(reqDir.c_str(), nullptr);
    const std::wstring tmp = reqDir + L"\\" + util::W(id) + L".tmp", fin = reqDir + L"\\" + util::W(id) + L".req";
    if (!util::WriteFile(tmp, line + "\n")) return "";
    if (!MoveFileExW(tmp.c_str(), fin.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        DeleteFileW(tmp.c_str());
        return "";
    }
    return id;
}

bool WaitDone(const std::string& id, unsigned timeoutMs, int* exitCode, std::string* message) {
    const std::wstring dir = Dir();
    if (dir.empty() || !SafeWord(id)) return false;
    const std::wstring done = dir + L"\\requests\\" + util::W(id) + L".done";
    const ULONGLONG end = GetTickCount64() + timeoutMs;
    for (;;) {
        const std::string text = util::ReadFile(done);
        if (!text.empty()) {
            *exitCode = -1;
            message->clear();
            std::istringstream in(text);
            std::string line;
            while (std::getline(in, line)) {
                line = Trim(line);
                if (line.rfind("exit=", 0) == 0) *exitCode = atoi(line.c_str() + 5);
                else if (line.rfind("message=", 0) == 0) *message = line.substr(8);
            }
            return true;
        }
        if (GetTickCount64() >= end) return false;
        Sleep(250);
    }
}

std::string LogTail(const std::string& id) {
    const std::wstring dir = Dir();
    if (dir.empty() || !SafeWord(id)) return "";
    std::string text = Trim(util::ReadFile(dir + L"\\requests\\" + util::W(id) + L".log"));
    size_t nl = text.find_last_of('\n');
    if (nl != std::string::npos) text = Trim(text.substr(nl + 1));
    if (text.size() > 160) text.resize(160);
    return text;
}

std::string Dump(const Snapshot& s, bool actionsEnabled) {
    std::string out = "mac-tab\n";
    out += std::string("status_file|") + (s.ok ? "ok" : "unreadable") + "\n";
    out += std::string("watcher|") + (s.alive ? "alive" : "stopped") + "\n";
    out += std::string("steam_ready|") + (s.steamReady ? "yes" : "no") + "\n";
    out += std::string("marker|") + (s.attention ? "yes" : "no") + "\n";
    out += std::string("buttons|") + (actionsEnabled ? "enabled" : "disabled") + "\n";
    if (!s.ok) out += "error|" + s.error + "\n";
    for (const auto& it : s.items) {
        std::string b;
        if (it.canInstall) b += it.installLabel;
        if (it.canUndo) b += (b.empty() ? "" : ",") + it.undoLabel;
        if (b.empty()) b = "-";
        out += "item|" + it.id + "|" + it.title + "|" + it.status + "|" + it.statusText + "|" + b + "|" +
               ((it.canInstall && it.canUndo) ? "" : it.reason) + "\n";
    }
    return out;
}

}  // namespace mac
