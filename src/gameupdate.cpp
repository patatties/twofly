// UPDATE on a game card: per game the same download, checks and install result as the game's own self-updater
// (see gameupdate.h). Sources reproduced here:
//   GTA2        gta2-online  mod/launcher/launcher.c (self_update, rewrite_exe), mod/dplay/updcore.c
//   Death Rally death-rally-online mod/launcher/launcher.c (self_update, rewrite_exe), mod/common/updcore.c
//   Generals    generals-zero-hour-online mod/launcher/launcher.c (fetch_body, update_finish, rewrite_thread)
//   CoD4        cod4-online src/launcher/update.cpp (SelfUpdate, ApplyMod, ApplyCod4x), pack.cpp (AppendToDat),
//               brand.cpp, common/dat.cpp
//   CoD2        cod2-online launcher/selfupdate.h (LauncherSelfUpdate, RebuildExe), launcher/update.h (UpdateCheck)
//   FIFA 98     fifa98-online mod/launcher/launcher.c (self_update)
//   SWAT 4      swat-4-online src/launcher/update.cpp (SelfUpdate, ApplyMod, StageSingle, ApplySingle), pack.cpp
//               (AppendToDat, ReplaceHead), brand.cpp, common/dat.cpp
//   FlatOut 2   flatout-2-online spike/update.h (Check, Icon, Put, Write, Apply), pack.h
//   Velvet Table velvet-table-online game/updater.gd (check via the release feed, install, extract_exe, replace_exe)
//   Self-updaters with a production --update-only switch (Left 4 Dead 2): the exe itself, run hidden
#include "gameupdate.h"

#include <windows.h>
#include <bcrypt.h>
#include <shlobj.h>
#include <tlhelp32.h>
#include <winhttp.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <sstream>
#include <vector>

#include "cloud.h"
#include "json.h"
#include "modfolder.h"
#include "running.h"
#include "util.h"

namespace gameupdate {
namespace {

using json::J;
using json::ParseJson;

using Progress = std::function<void(int)>;

void Log(const std::string& s) { util::Log("game-update: " + s); }

std::wstring Env(const wchar_t* name) {
    wchar_t buf[2048];
    DWORD n = GetEnvironmentVariableW(name, buf, 2048);
    return n && n < 2048 ? std::wstring(buf, n) : std::wstring();
}

std::string Lower(std::string s) {
    for (auto& c : s) c = (char)tolower((unsigned char)c);
    return s;
}

bool IEq(const std::string& a, const std::string& b) { return _stricmp(a.c_str(), b.c_str()) == 0; }

bool EndsWith(const std::string& s, const std::string& end) {
    return s.size() >= end.size() && s.compare(s.size() - end.size(), end.size(), end) == 0;
}

bool Exists(const std::wstring& p) { return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES; }
bool IsDir(const std::wstring& p) {
    DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}
void MkDirs(const std::wstring& dir) { SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr); }

void RemoveTree(const std::wstring& dir) {
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            std::wstring n = fd.cFileName;
            if (n == L"." || n == L"..") continue;
            std::wstring p = dir + L"\\" + n;
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) RemoveTree(p);
            else {
                SetFileAttributesW(p.c_str(), FILE_ATTRIBUTE_NORMAL);
                DeleteFileW(p.c_str());
            }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    RemoveDirectoryW(dir.c_str());
}

std::string Err() { return std::to_string(GetLastError()); }

// ---------------------------------------------------------------- files

struct File {
    HANDLE h = INVALID_HANDLE_VALUE;
    uint64_t size = 0;
    File() = default;
    File(const File&) = delete;
    File& operator=(const File&) = delete;
    ~File() { Close(); }
    bool Open(const std::wstring& path) {
        Close();
        h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                        OPEN_EXISTING, 0, nullptr);
        if (h == INVALID_HANDLE_VALUE) return false;
        LARGE_INTEGER sz;
        if (!GetFileSizeEx(h, &sz)) return Close(), false;
        size = (uint64_t)sz.QuadPart;
        return true;
    }
    void Close() {
        if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
        h = INVALID_HANDLE_VALUE;
    }
    bool Read(uint64_t off, void* buf, size_t n) const {
        auto* b = (char*)buf;
        while (n) {
            DWORD k = n > (64u << 20) ? (64u << 20) : (DWORD)n, got = 0;
            OVERLAPPED ov{};
            ov.Offset = (DWORD)off;
            ov.OffsetHigh = (DWORD)(off >> 32);
            if (!ReadFile(h, b, k, &got, &ov) || got != k) return false;
            b += k;
            off += k;
            n -= k;
        }
        return true;
    }
    bool ReadStr(uint64_t off, size_t n, std::string* out) const {
        out->assign(n, '\0');
        return n == 0 || Read(off, &(*out)[0], n);
    }
};

std::string ReadWhole(const std::wstring& path, size_t max = 256u << 20) {
    File f;
    std::string s;
    if (!f.Open(path) || f.size > max || !f.ReadStr(0, (size_t)f.size, &s)) return {};
    return s;
}

bool WriteWhole(const std::wstring& path, const std::string& data) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD w = 0;
    bool ok = (data.empty() || (::WriteFile(h, data.data(), (DWORD)data.size(), &w, nullptr) && w == data.size())) &&
              FlushFileBuffers(h);
    CloseHandle(h);
    if (!ok) DeleteFileW(path.c_str());
    return ok;
}

// Sequential writer with a running position (the paks store absolute offsets).
struct Out {
    HANDLE h = INVALID_HANDLE_VALUE;
    uint64_t pos = 0;
    bool ok = true;
    std::vector<char> buf;
    std::function<void(uint64_t)> tick;  // bytes copied so far
    uint64_t copied = 0;
    ~Out() { Close(); }
    bool Create(const std::wstring& path, DWORD disposition = CREATE_ALWAYS) {
        h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, disposition, FILE_ATTRIBUTE_NORMAL, nullptr);
        ok = h != INVALID_HANDLE_VALUE;
        return ok;
    }
    void Put(const void* p, size_t n) {
        DWORD w = 0;
        if (ok && n && !(::WriteFile(h, p, (DWORD)n, &w, nullptr) && w == n)) ok = false;
        pos += n;
    }
    void Copy(const File& f, uint64_t off, uint64_t n) {
        if (buf.empty()) buf.resize(4u << 20);
        while (ok && n) {
            size_t k = n > buf.size() ? buf.size() : (size_t)n;
            if (!f.Read(off, buf.data(), k)) {
                ok = false;
                break;
            }
            Put(buf.data(), k);
            off += k;
            n -= k;
            copied += k;
            if (tick) tick(copied);
        }
    }
    bool Finish() {
        if (ok && !FlushFileBuffers(h)) ok = false;
        Close();
        return ok;
    }
    void Close() {
        if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
        h = INVALID_HANDLE_VALUE;
    }
};

// Swaps `fresh` in for `exe`: exe -> old, fresh -> exe (back on failure). The old exe is deleted right away when
// possible (the game is not running), else left hidden for the game's own clean-up at its next start.
bool SwapIn(const std::wstring& exe, const std::wstring& fresh, const std::wstring& old, DWORD flags, std::string* why) {
    SetFileAttributesW(old.c_str(), FILE_ATTRIBUTE_NORMAL);
    DeleteFileW(old.c_str());
    if (!MoveFileExW(exe.c_str(), old.c_str(), flags)) {
        DWORD e = GetLastError();
        *why = util::N(exe.substr(exe.find_last_of(L'\\') + 1)) +
               (e == ERROR_SHARING_VIOLATION || e == ERROR_ACCESS_DENIED ? " is in use: close the game and try again"
                                                                          : " cannot be replaced (error " + std::to_string(e) + ")");
        DeleteFileW(fresh.c_str());
        return false;
    }
    if (!MoveFileExW(fresh.c_str(), exe.c_str(), flags)) {
        *why = "cannot put the new exe in place (error " + Err() + "), old one restored";
        MoveFileExW(old.c_str(), exe.c_str(), flags);
        DeleteFileW(fresh.c_str());
        return false;
    }
    if (!DeleteFileW(old.c_str())) SetFileAttributesW(old.c_str(), FILE_ATTRIBUTE_HIDDEN);
    return true;
}

bool FreeSpace(const std::wstring& exe, uint64_t need, std::string* why) {
    std::wstring dir = exe.substr(0, exe.find_last_of(L'\\') + 1);
    ULARGE_INTEGER freeB;
    if (GetDiskFreeSpaceExW(dir.c_str(), &freeB, nullptr, nullptr) && freeB.QuadPart < need) {
        *why = "not enough free space next to the exe (" + std::to_string(need >> 20) + " MB needed)";
        return false;
    }
    return true;
}

bool CloudOnly(const std::wstring& path) {
    DWORD a = GetFileAttributesW(path.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & (FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS | FILE_ATTRIBUTE_OFFLINE));
}

// ---------------------------------------------------------------- SHA-256

struct Sha {
    BCRYPT_ALG_HANDLE a = nullptr;
    BCRYPT_HASH_HANDLE h = nullptr;
    Sha() {
        BCryptOpenAlgorithmProvider(&a, BCRYPT_SHA256_ALGORITHM, nullptr, 0);
        if (a) BCryptCreateHash(a, &h, nullptr, 0, nullptr, 0, 0);
    }
    ~Sha() {
        if (h) BCryptDestroyHash(h);
        if (a) BCryptCloseAlgorithmProvider(a, 0);
    }
    void Update(const void* p, size_t n) {
        auto* b = (const unsigned char*)p;
        while (n) {
            ULONG k = n > (1u << 24) ? (1u << 24) : (ULONG)n;
            BCryptHashData(h, (PUCHAR)b, k, 0);
            b += k;
            n -= k;
        }
    }
    void Final(unsigned char out[32]) { BCryptFinishHash(h, out, 32, 0); }
    std::string Hex() {
        unsigned char d[32];
        Final(d);
        char x[65];
        for (int i = 0; i < 32; ++i) std::snprintf(x + i * 2, 3, "%02x", d[i]);
        return std::string(x, 64);
    }
};

std::string ShaHex(const void* p, size_t n) {
    Sha s;
    s.Update(p, n);
    return s.Hex();
}
std::string ShaHex(const std::string& d) { return ShaHex(d.data(), d.size()); }

bool FileSha(const std::wstring& path, uint64_t* size, std::string* hex) {
    File f;
    if (!f.Open(path)) return false;
    Sha s;
    std::vector<char> buf(1u << 20);
    for (uint64_t off = 0; off < f.size;) {
        size_t k = (size_t)std::min<uint64_t>(buf.size(), f.size - off);
        if (!f.Read(off, buf.data(), k)) return false;
        s.Update(buf.data(), k);
        off += k;
    }
    *size = f.size;
    *hex = s.Hex();
    return true;
}

bool IsHex64(const std::string& s) {
    if (s.size() != 64) return false;
    for (char c : s)
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    return true;
}

// ---------------------------------------------------------------- HTTP

// GET a full URL (redirects followed). headers: extra request headers or nullptr. progress(done, total).
bool HttpGet(const std::string& url8, std::string* body, size_t maxBytes, const wchar_t* headers,
             const std::function<void(uint64_t, uint64_t)>& progress = nullptr, DWORD* statusOut = nullptr) {
    body->clear();
    std::wstring url = util::W(url8);
    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof uc;
    wchar_t host[256], path[2048], extra[2048];
    uc.lpszHostName = host;
    uc.dwHostNameLength = 256;
    uc.lpszUrlPath = path;
    uc.dwUrlPathLength = 2048;
    uc.lpszExtraInfo = extra;
    uc.dwExtraInfoLength = 2048;
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &uc) || uc.nScheme != INTERNET_SCHEME_HTTPS) return false;
    std::wstring pq = std::wstring(path, uc.dwUrlPathLength) + std::wstring(extra, uc.dwExtraInfoLength);
    HINTERNET s = WinHttpOpen(L"twofly-gameupdate", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                              WINHTTP_NO_PROXY_BYPASS, 0);
    if (!s)
        s = WinHttpOpen(L"twofly-gameupdate", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME,
                        WINHTTP_NO_PROXY_BYPASS, 0);
    if (!s) return false;
    WinHttpSetTimeouts(s, 10000, 10000, 15000, 30000);
    bool ok = false;
    DWORD status = 0;
    HINTERNET c = WinHttpConnect(s, std::wstring(host, uc.dwHostNameLength).c_str(), uc.nPort, 0);
    HINTERNET r = c ? WinHttpOpenRequest(c, L"GET", pq.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                         WINHTTP_FLAG_SECURE)
                    : nullptr;
    if (r && WinHttpSendRequest(r, headers ? headers : WINHTTP_NO_ADDITIONAL_HEADERS, headers ? (DWORD)-1L : 0,
                                WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
        WinHttpReceiveResponse(r, nullptr)) {
        DWORD len = sizeof status;
        WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                            &status, &len, WINHTTP_NO_HEADER_INDEX);
        if (status == 200) {
            DWORD total = 0, tl = sizeof total;
            if (!WinHttpQueryHeaders(r, WINHTTP_QUERY_CONTENT_LENGTH | WINHTTP_QUERY_FLAG_NUMBER,
                                     WINHTTP_HEADER_NAME_BY_INDEX, &total, &tl, WINHTTP_NO_HEADER_INDEX))
                total = 0;
            ok = true;
            for (;;) {
                DWORD avail = 0;
                if (!WinHttpQueryDataAvailable(r, &avail)) {
                    ok = false;
                    break;
                }
                if (!avail) break;
                size_t old = body->size();
                if (old + avail > maxBytes) {
                    ok = false;
                    break;
                }
                body->resize(old + avail);
                DWORD got = 0;
                if (!WinHttpReadData(r, &(*body)[old], avail, &got)) {
                    ok = false;
                    break;
                }
                body->resize(old + got);
                if (progress) progress(body->size(), total);
            }
        }
    }
    if (r) WinHttpCloseHandle(r);
    if (c) WinHttpCloseHandle(c);
    WinHttpCloseHandle(s);
    if (statusOut) *statusOut = status;
    if (!ok) Log("GET " + url8 + " failed (http " + std::to_string(status) + ", " + std::to_string(body->size()) +
                 " bytes)");
    return ok;
}

const wchar_t kGithubJson[] = L"Accept: application/vnd.github+json\r\n";

// Maps a download's progress onto [from, to] of the card's percentage.
std::function<void(uint64_t, uint64_t)> Span(const Progress& p, int from, int to, uint64_t expected = 0) {
    return [p, from, to, expected](uint64_t done, uint64_t total) {
        if (!total) total = expected;
        if (total) p(from + (int)((to - from) * std::min<uint64_t>(done, total) / total));
    };
}

// ---------------------------------------------------------------- versions

// updcore.c upd_version_cmp: 3 parts, leading 'v' ignored
int Cmp3(const char* a, const char* b) {
    if (*a == 'v') a++;
    if (*b == 'v') b++;
    for (int i = 0; i < 3; i++) {
        long x = strtol(a, (char**)&a, 10), y = strtol(b, (char**)&b, 10);
        if (x != y) return x < y ? -1 : 1;
        if (*a == '.') a++;
        if (*b == '.') b++;
    }
    return 0;
}
int Cmp3(const std::string& a, const std::string& b) { return Cmp3(a.c_str(), b.c_str()); }

bool VerOk(const std::string& v) {  // digits and dots only
    if (v.empty() || v.size() > 20 || v[0] == '.') return false;
    for (char c : v)
        if (!(c >= '0' && c <= '9') && c != '.') return false;
    return true;
}

// Generals' version_cmp: every part
int CmpAll(const std::string& as, const std::string& bs) {
    const char *a = as.c_str(), *b = bs.c_str();
    while (*a || *b) {
        unsigned long x = strtoul(a, (char**)&a, 10), y = strtoul(b, (char**)&b, 10);
        if (x != y) return x < y ? -1 : 1;
        if (*a == '.') a++;
        if (*b == '.') b++;
        if (*a && !isdigit((unsigned char)*a)) break;
        if (*b && !isdigit((unsigned char)*b)) break;
    }
    return 0;
}

// cod2 json_ver.h ParseVer / VerNewer
bool ParseVer(const std::string& v0, std::vector<int>& out) {
    std::string v = v0;
    if (!v.empty() && (v[0] == 'v' || v[0] == 'V')) v.erase(0, 1);
    out.clear();
    size_t i = 0;
    if (v.empty()) return false;
    for (;;) {
        size_t st = i;
        while (i < v.size() && v[i] >= '0' && v[i] <= '9') i++;
        if (i == st || i - st > 6) return false;
        out.push_back(atoi(v.substr(st, i - st).c_str()));
        if (i == v.size()) return true;
        if (v[i] != '.' || out.size() >= 4) return false;
        i++;
    }
}
int VerCmp(std::vector<int> a, std::vector<int> b) {
    size_t n = std::max(a.size(), b.size());
    a.resize(n, 0);
    b.resize(n, 0);
    for (size_t i = 0; i < n; i++)
        if (a[i] != b[i]) return a[i] < b[i] ? -1 : 1;
    return 0;
}
std::string VerStr(const std::vector<int>& v) {
    std::string s;
    for (size_t i = 0; i < v.size(); i++) s += (i ? "." : "") + std::to_string(v[i]);
    return s;
}
bool VerNewer(const std::string& a, const std::string& b) {
    std::vector<int> x, y;
    if (!ParseVer(a, x)) return false;
    if (!ParseVer(b, y)) y = {0};
    return VerCmp(x, y) > 0;
}

// ---------------------------------------------------------------- inflate + zip (updcore.c, after zlib's puff.c)

struct Inf {
    const uint8_t* in;
    size_t inLen, inPos;
    uint8_t* out;
    size_t outLen, outPos;
    uint32_t bitbuf;
    int bitcnt;
    bool err;
};
struct Huff {
    short count[16], symbol[288];
};

int Bits(Inf& s, int need) {
    uint32_t v = s.bitbuf;
    while (s.bitcnt < need) {
        if (s.inPos >= s.inLen) {
            s.err = true;
            return 0;
        }
        v |= (uint32_t)s.in[s.inPos++] << s.bitcnt;
        s.bitcnt += 8;
    }
    s.bitbuf = v >> need;
    s.bitcnt -= need;
    return (int)(v & ((1u << need) - 1));
}

int Decode(Inf& s, const Huff& h) {
    int code = 0, first = 0, index = 0;
    for (int len = 1; len < 16; len++) {
        code |= Bits(s, 1);
        if (s.err) return -1;
        int count = h.count[len];
        if (code - count < first) return h.symbol[index + (code - first)];
        index += count;
        first = (first + count) << 1;
        code <<= 1;
    }
    s.err = true;
    return -1;
}

int Build(Huff& h, const short* length, int n) {
    short offs[16];
    memset(h.count, 0, sizeof h.count);
    for (int i = 0; i < n; i++) h.count[length[i]]++;
    if (h.count[0] == n) return 0;
    int left = 1;
    for (int len = 1; len < 16; len++) {
        left <<= 1;
        left -= h.count[len];
        if (left < 0) return -1;
    }
    offs[1] = 0;
    for (int len = 1; len < 15; len++) offs[len + 1] = (short)(offs[len] + h.count[len]);
    for (int i = 0; i < n; i++)
        if (length[i]) h.symbol[offs[length[i]]++] = (short)i;
    return 0;
}

int Codes(Inf& s, const Huff& lit, const Huff& dist) {
    static const short lbase[29] = {3,  4,  5,  6,  7,  8,  9,  10, 11,  13,  15,  17,  19,  23, 27,
                                    31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
    static const short lext[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
    static const short dbase[30] = {1,   2,   3,   4,   5,   7,    9,    13,   17,   25,   33,   49,   65,    97,    129,
                                    193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
    static const short dext[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
    for (;;) {
        int sym = Decode(s, lit);
        if (sym < 0 || s.err) return -1;
        if (sym < 256) {
            if (s.outPos >= s.outLen) return -1;
            s.out[s.outPos++] = (uint8_t)sym;
        } else if (sym == 256) {
            return 0;
        } else {
            sym -= 257;
            if (sym >= 29) return -1;
            int len = lbase[sym] + Bits(s, lext[sym]);
            int ds = Decode(s, dist);
            if (ds < 0 || ds >= 30 || s.err) return -1;
            size_t d = (size_t)(dbase[ds] + Bits(s, dext[ds]));
            if (s.err || d > s.outPos || s.outPos + len > s.outLen) return -1;
            for (; len; len--, s.outPos++) s.out[s.outPos] = s.out[s.outPos - d];
        }
    }
}

bool InflateRaw(const uint8_t* in, size_t inLen, uint8_t* out, size_t outLen) {
    Inf s{in, inLen, 0, out, outLen, 0, 0, 0, false};
    static const uint8_t order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
    Huff lit, dist;
    short len[320];
    int last;
    do {
        last = Bits(s, 1);
        int type = Bits(s, 2);
        if (s.err) return false;
        if (type == 0) {
            s.bitbuf = 0;
            s.bitcnt = 0;
            if (s.inPos + 4 > s.inLen) return false;
            size_t n = s.in[s.inPos] | s.in[s.inPos + 1] << 8;
            if ((n ^ (size_t)(s.in[s.inPos + 2] | s.in[s.inPos + 3] << 8)) != 0xFFFF) return false;
            s.inPos += 4;
            if (s.inPos + n > s.inLen || s.outPos + n > s.outLen) return false;
            memcpy(s.out + s.outPos, s.in + s.inPos, n);
            s.inPos += n;
            s.outPos += n;
            continue;
        }
        if (type == 1) {
            int i = 0;
            for (; i < 144; i++) len[i] = 8;
            for (; i < 256; i++) len[i] = 9;
            for (; i < 280; i++) len[i] = 7;
            for (; i < 288; i++) len[i] = 8;
            Build(lit, len, 288);
            for (i = 0; i < 30; i++) len[i] = 5;
            Build(dist, len, 30);
        } else if (type == 2) {
            int nlen = Bits(s, 5) + 257, ndist = Bits(s, 5) + 1, ncode = Bits(s, 4) + 4;
            if (s.err || nlen > 286 || ndist > 30) return false;
            memset(len, 0, sizeof len);
            for (int i = 0; i < ncode; i++) len[order[i]] = (short)Bits(s, 3);
            if (s.err || Build(lit, len, 19)) return false;
            int i = 0;
            while (i < nlen + ndist) {
                int sym = Decode(s, lit);
                if (sym < 0 || s.err) return false;
                if (sym < 16) {
                    len[i++] = (short)sym;
                    continue;
                }
                short v = 0;
                int rep;
                if (sym == 16) {
                    if (!i) return false;
                    v = len[i - 1];
                    rep = 3 + Bits(s, 2);
                } else if (sym == 17) {
                    rep = 3 + Bits(s, 3);
                } else {
                    rep = 11 + Bits(s, 7);
                }
                if (s.err || i + rep > nlen + ndist) return false;
                while (rep--) len[i++] = v;
            }
            if (!len[256] || Build(lit, len, nlen) || Build(dist, len + nlen, ndist)) return false;
        } else {
            return false;
        }
        if (Codes(s, lit, dist)) return false;
    } while (!last);
    return s.outPos == s.outLen;
}

uint32_t Crc32(const uint8_t* p, size_t n) {
    static uint32_t table[256];
    if (!table[1])
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t c = i;
            for (int k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            table[i] = c;
        }
    uint32_t c = 0xFFFFFFFFu;
    while (n--) c = table[(c ^ *p++) & 0xFF] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

uint32_t Rd16(const uint8_t* p) { return p[0] | p[1] << 8; }
uint32_t Rd32(const uint8_t* p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

constexpr uint32_t kMaxZip = 32u << 20;

using ZFile = ZipFile;

// updcore.c name_allowed: plain names, never Rockstar's/Remedy's files, dgVoodoo or the player's settings
bool NameAllowed(const std::string& n) {
    static const char* deny[] = {"ddraw.dll",    "d3dimm.dll",   "3dfx.dll",    "d3dpoly.dll",
                                 "dmaglide.dll", "dmavideo.dll", "polygon.dll", "binkw32.dll",
                                 "d3ddll.dll",   "mss32.dll",    "readme.txt",  "license.txt"};
    if (n.empty() || n.find_first_of("/\\:") != std::string::npos || n.find("..") != std::string::npos || n[0] == '.')
        return false;
    for (const char* d : deny)
        if (IEq(n, d)) return false;
    if (n == "LICENSE" || IEq(n, "LICENSE")) return true;
    size_t dot = n.find_last_of('.');
    if (dot == std::string::npos) return false;
    std::string ext = Lower(n.substr(dot));
    return ext == ".dll" || ext == ".ps1" || ext == ".cmd" || ext == ".txt" || ext == ".md";
}

// updcore.c upd_zip_read: the allowed entries, CRC-checked; false on a bad zip. accept: > 0 take the entry, 0 skip
// it, < 0 refuse the whole zip (gameupdate::Unzip).
bool ZipRead(const std::string& zs, std::vector<ZFile>* files, const std::function<int(const std::string&)>& accept,
             uint32_t maxEntry = kMaxZip) {
    const uint8_t* z = (const uint8_t*)zs.data();
    size_t n = zs.size();
    if (n < 22) return false;
    size_t e = n - 22;
    for (size_t stop = n > 65557 ? n - 65557 : 0; e > stop && Rd32(z + e) != 0x06054b50; e--) {
    }
    if (Rd32(z + e) != 0x06054b50) return false;
    uint32_t count = Rd16(z + e + 10);
    size_t cd = Rd32(z + e + 16);
    for (uint32_t i = 0; i < count; i++) {
        if (cd + 46 > n || Rd32(z + cd) != 0x02014b50) return false;
        const uint8_t* h = z + cd;
        uint32_t flags = Rd16(h + 8), method = Rd16(h + 10), crc = Rd32(h + 16), csize = Rd32(h + 20), usize = Rd32(h + 24);
        uint32_t nlen = Rd16(h + 28), xlen = Rd16(h + 30), clen = Rd16(h + 32), loc = Rd32(h + 42);
        if (cd + 46 + nlen > n) return false;
        std::string name((const char*)h + 46, nlen);
        cd += 46 + nlen + xlen + clen;
        int take = accept(name);
        if (take < 0) {
            Log("the zip holds a file that does not belong there: " + name);
            return false;
        }
        if (!take) continue;
        if ((flags & 1) || (method != 0 && method != 8) || usize > maxEntry || files->size() >= 16) return false;
        if ((size_t)loc + 30 > n || Rd32(z + loc) != 0x04034b50) return false;
        size_t data = loc + 30 + Rd16(z + loc + 26) + Rd16(z + loc + 28);
        if (data > n || csize > n - data) return false;
        ZFile f;
        f.name = name;
        f.data.assign(usize, '\0');
        uint8_t* out = (uint8_t*)&f.data[0];
        bool ok = method == 0 ? (csize == usize && (memcpy(out, z + data, usize), true))
                              : InflateRaw(z + data, csize, out, usize);
        if (!ok || Crc32(out, usize) != crc) {
            Log(name + " in the zip is damaged");
            return false;
        }
        files->push_back(std::move(f));
    }
    return true;
}

// updcore.c upd_dll_bytes_ok: our 32-bit DLL with "<marker><version>\0" inside
bool DllOk(const std::string& d, const std::string& marker, const std::string& version) {
    const uint8_t* p = (const uint8_t*)d.data();
    size_t size = d.size();
    if (size < 4096 || p[0] != 'M' || p[1] != 'Z') return false;
    uint32_t pe = Rd32(p + 0x3C);
    if (pe > size - 24 || Rd32(p + pe) != 0x00004550 || Rd16(p + pe + 4) != 0x14C || !(Rd16(p + pe + 22) & 0x2000))
        return false;
    std::string m = marker + version;
    m.push_back('\0');
    return d.find(m) != std::string::npos;
}

// ================================================================ GTA2 and Death Rally (G2PAK / DRPAK)

#pragma pack(push, 1)
struct G2Entry {
    uint32_t name_off;
    uint16_t name_len;
    uint8_t kind, flags;
    uint64_t data_off;
    uint32_t data_size;
    uint32_t size;
    uint32_t reserved[2];
};
struct G2Footer {
    char magic[8];
    uint64_t entries;
    uint32_t count, reserved;
};
#pragma pack(pop)
static_assert(sizeof(G2Entry) == 32 && sizeof(G2Footer) == 24, "pak layout");

struct G2Spec {
    const char* id;
    const char* repo;    // patatties/<repo>; asset <repo>-<version>.zip
    const char* magic;   // footer magic
    const char* marker;  // "GTA2ONLINE-VERSION="
    const char* dll;     // the DLL that carries the marker
    const char* suffix;  // <exe>.<suffix>-new, <exe>.<pid>.<suffix>-old
    bool addMissing;     // Death Rally: mod files the archive does not hold yet are added
    std::vector<std::string> modFiles;
};

const G2Spec kGta2{"gta2", "gta2-online", "G2PAK001", "GTA2ONLINE-VERSION=", "dplayx.dll", "gta2online", false,
                   {"dplayx.dll", "steam_api.dll"}};
const G2Spec kDeathRally{"deathrally", "death-rally-online", "DRPAK001", "DRONLINE-VERSION=", "SDL.dll", "dronline",
                         true, {"SDL.dll", "steam_api.dll"}};

struct G2Pak {
    File f;
    G2Footer ft{};
    std::vector<G2Entry> ent;
    std::vector<std::string> name;
    bool Open(const std::wstring& path, const char* magic) {
        if (!f.Open(path) || f.size < sizeof ft || !f.Read(f.size - sizeof ft, &ft, sizeof ft) ||
            memcmp(ft.magic, magic, 8) || ft.count > 100000 || ft.entries + (uint64_t)ft.count * sizeof(G2Entry) > f.size)
            return false;
        ent.resize(ft.count);
        if (ft.count && !f.Read(ft.entries, ent.data(), ent.size() * sizeof(G2Entry))) return false;
        name.resize(ft.count);
        for (uint32_t i = 0; i < ft.count; i++)
            if (!f.ReadStr(ent[i].name_off, ent[i].name_len, &name[i])) return false;
        return true;
    }
};

std::wstring ProfileRoot() {
    std::wstring t = Env(L"TWOFLY_TEST_PROFILE_ROOT");
    return t.empty() ? games::MyGames() : t;
}

// Death Rally builds its profile from %USERPROFILE% (never the redirected Documents folder).
std::wstring G2Profile(const G2Spec& s) {
    std::wstring t = Env(L"TWOFLY_TEST_PROFILE_ROOT");
    if (!strcmp(s.id, "gta2")) return (t.empty() ? games::MyGames() : t) + L"\\GTA2";
    if (t.empty()) t = Env(L"USERPROFILE") + L"\\Documents\\My Games";
    return t + L"\\Death Rally";
}

// launcher.c own_version: the marker in the archive's DLL
std::string G2OwnVersion(const G2Pak& p, const G2Spec& s) {
    for (uint32_t i = 0; i < p.ft.count; i++) {
        if (!IEq(p.name[i], s.dll) || p.ent[i].size > kMaxZip) continue;
        std::string b;
        if (!p.f.ReadStr(p.ent[i].data_off, p.ent[i].size, &b)) return {};
        size_t k = b.find(s.marker);
        while (k != std::string::npos) {
            size_t v = k + strlen(s.marker), n = 0;
            while (n < 20 && v + n < b.size() && (isdigit((unsigned char)b[v + n]) || b[v + n] == '.')) n++;
            if (n && n < 20 && v + n < b.size() && b[v + n] == 0) return b.substr(v, n);
            k = b.find(s.marker, k + 1);
        }
        return {};
    }
    return {};
}

bool G2CacheVersionOk(const std::wstring& root, const std::string& v, const G2Spec& s) {
    std::string d = ReadWhole(root + L"\\" + util::W(v) + L"\\" + util::W(s.dll), kMaxZip);
    return !d.empty() && DllOk(d, s.marker, v);
}

// upd_cache_best: the newest kept version above `current` with a good DLL
std::string G2CacheBest(const std::wstring& root, const std::string& current, const G2Spec& s) {
    std::string best;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((root + L"\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return best;
    do {
        std::string n = util::N(fd.cFileName);
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || !VerOk(n) || Cmp3(n, current) <= 0) continue;
        if (!best.empty() && Cmp3(n, best) <= 0) continue;
        if (G2CacheVersionOk(root, n, s)) best = n;
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return best;
}

// upd_cache_store: written to <version>.<pid>.tmp, then renamed (never half there). *created: a new folder.
bool G2CacheStore(const std::wstring& root, const std::string& v, const std::vector<ZFile>& files, const G2Spec& s,
                  bool* created) {
    *created = false;
    MkDirs(root);
    std::wstring dst = root + L"\\" + util::W(v);
    if (G2CacheVersionOk(root, v, s)) return true;
    std::wstring tmp = root + L"\\" + util::W(v) + L"." + std::to_wstring(GetCurrentProcessId()) + L".tmp";
    RemoveTree(tmp);
    CreateDirectoryW(tmp.c_str(), nullptr);
    bool ok = true;
    for (const auto& f : files) {
        if (!IEq(f.name, s.dll) && !IEq(f.name, "steam_api.dll")) continue;
        ok = ok && WriteWhole(tmp + L"\\" + util::W(f.name), f.data);
    }
    if (ok) {
        RemoveTree(dst);  // a damaged folder of that version makes way
        ok = MoveFileExW(tmp.c_str(), dst.c_str(), 0) != 0;
    }
    if (!ok) {
        Log("cannot keep version " + v + " in " + util::N(root) + " (error " + Err() + ")");
        RemoveTree(tmp);
        return G2CacheVersionOk(root, v, s);
    }
    *created = true;
    Log("version " + v + " kept in " + util::N(dst));
    return true;
}

// launcher.c rewrite_exe: the exe with the kept version's mod files in its archive, swapped in by renaming
bool G2Rewrite(const std::wstring& exe, const std::wstring& root, const std::string& version, const G2Spec& s,
               const Progress& progress, std::string* why) {
    G2Pak p;
    if (!p.Open(exe, s.magic)) return *why = "the exe is not a one-file build (no archive)", false;
    size_t nm = s.modFiles.size();
    std::vector<std::string> repl(nm);
    std::vector<bool> have(nm, false);
    for (size_t i = 0; i < nm; i++) {
        std::wstring from = root + L"\\" + util::W(version) + L"\\" + util::W(s.modFiles[i]);
        if (!Exists(from)) continue;
        repl[i] = ReadWhole(from, kMaxZip);
        have[i] = !repl[i].empty();
    }
    if (!have[0] || !DllOk(repl[0], s.marker, version)) return *why = "the kept " + std::string(s.dll) + " is not valid", false;
    if (!FreeSpace(exe, p.f.size + (64u << 20), why)) return false;

    std::wstring suffix = util::W(s.suffix);
    std::wstring neu = exe + L"." + suffix + L"-new";
    std::wstring old = exe + L"." + std::to_wstring(GetCurrentProcessId()) + L"." + suffix + L"-old";
    DeleteFileW(neu.c_str());
    Out out;
    if (!out.Create(neu)) return *why = "cannot write " + util::N(neu) + " (error " + Err() + ")", false;
    uint64_t first = UINT64_MAX;
    for (const auto& e : p.ent) first = std::min<uint64_t>(first, std::min<uint64_t>(e.data_off, e.name_off));
    if (first == UINT64_MAX) first = p.ft.entries;
    uint64_t total = p.f.size ? p.f.size : 1;
    out.tick = [&](uint64_t done) { progress((int)(done * 100 / total)); };
    out.Copy(p.f, 0, first);  // the launcher
    std::vector<int> add;
    if (s.addMissing)
        for (size_t k = 0; k < nm; k++) {
            bool inPak = false;
            for (const auto& n : p.name) inPak = inPak || IEq(n, s.modFiles[k]);
            if (!inPak && have[k]) add.push_back((int)k);
        }
    uint32_t count = p.ft.count + (uint32_t)add.size();
    std::vector<G2Entry> ne(count);
    for (uint32_t i = 0; out.ok && i < p.ft.count; i++) {
        ne[i] = p.ent[i];
        ne[i].data_off = out.pos;
        int r = -1;
        for (size_t k = 0; k < nm; k++)
            if (IEq(p.name[i], s.modFiles[k])) r = (int)k;
        if (r >= 0 && have[r]) {
            out.Put(repl[r].data(), repl[r].size());
            ne[i].data_size = ne[i].size = (uint32_t)repl[r].size();
        } else {
            out.Copy(p.f, p.ent[i].data_off, p.ent[i].size);
        }
    }
    for (size_t a = 0; out.ok && a < add.size(); a++) {
        G2Entry& e = ne[p.ft.count + a];
        memset(&e, 0, sizeof e);
        e.flags = 1;  // PAK_EXTRACT
        e.data_off = out.pos;
        e.name_len = (uint16_t)s.modFiles[add[a]].size();
        e.data_size = e.size = (uint32_t)repl[add[a]].size();
        out.Put(repl[add[a]].data(), repl[add[a]].size());
        Log(s.modFiles[add[a]] + " added to the exe");
    }
    for (uint32_t i = 0; out.ok && i < count; i++) {
        ne[i].name_off = (uint32_t)out.pos;
        const std::string& n = i < p.ft.count ? p.name[i] : s.modFiles[add[i - p.ft.count]];
        out.Put(n.data(), i < p.ft.count ? p.ent[i].name_len : n.size());
    }
    G2Footer ft = p.ft;
    ft.entries = out.pos;
    ft.count = count;
    if (out.ok) out.Put(ne.data(), ne.size() * sizeof(G2Entry));
    if (out.ok) out.Put(&ft, sizeof ft);
    uint64_t written = out.pos;
    bool ok = out.Finish();
    if (ok) {  // read back: footer, table and the new DLL
        G2Pak chk;
        ok = chk.Open(neu, s.magic) && chk.f.size == written && chk.ft.count == count;
        for (uint32_t i = 0; ok && i < chk.ft.count; i++) {
            const G2Entry& e = chk.ent[i];
            if (e.data_off + e.size > chk.ft.entries || (i < p.ft.count && e.name_len != p.ent[i].name_len)) ok = false;
            else if (IEq(chk.name[i], s.dll)) {
                std::string d;
                ok = chk.f.ReadStr(e.data_off, e.size, &d) && DllOk(d, s.marker, version);
            }
        }
        if (ok && G2OwnVersion(chk, s) != version) ok = false;
    }
    if (!ok) {
        *why = "writing " + util::N(neu) + " failed (error " + Err() + ")";
        DeleteFileW(neu.c_str());
        return false;
    }
    p.f.Close();
    return SwapIn(exe, neu, old, 0, why);
}

struct ReleaseAsset {
    std::string version, url, sha;
};

// upd_fetch's choice: the newest release above `current` that has <repo>-<version>.zip
bool G2Pick(const J& list, const std::string& current, const G2Spec& s, ReleaseAsset* best) {
    bool found = false;
    std::vector<const J*> rels;
    if (list.t == J::Arr)
        for (const auto& r : list.a) rels.push_back(&r);
    else
        rels.push_back(&list);
    for (const J* r : rels) {
        std::string tag = r->GetStr("tag_name");
        std::string v = !tag.empty() && tag[0] == 'v' ? tag.substr(1) : tag;
        if (!VerOk(v) || Cmp3(v, current) <= 0 || (found && Cmp3(v, best->version) <= 0)) continue;
        const J* assets = r->Get("assets");
        if (!assets || assets->t != J::Arr) continue;
        std::string want = "/" + std::string(s.repo) + "-" + v + ".zip";
        for (const auto& a : assets->a) {
            std::string u = a.GetStr("browser_download_url");
            if (u.size() > want.size() && EndsWith(u, want)) {
                best->version = v;
                best->url = u;
                std::string d = a.GetStr("digest");
                best->sha = _strnicmp(d.c_str(), "sha256:", 7) == 0 ? Lower(d.substr(7)) : std::string();
                found = true;
                break;
            }
        }
    }
    return found;
}

bool G2Run(const games::Game& g, const G2Spec& s, const Progress& progress, std::string* msg) {
    G2Pak pak;
    if (!pak.Open(g.exe, s.magic)) return *msg = "not a one-file exe (no archive found)", false;
    std::string own = G2OwnVersion(pak, s);
    pak.f.Close();
    if (own.empty()) return *msg = "version not found in the exe", false;
    std::wstring root = G2Profile(s) + L"\\update";
    MkDirs(root);
    std::string have = G2CacheBest(root, own, s);
    Log(util::N(g.file) + ": exe " + own + (have.empty() ? "" : ", kept " + have) + ", profile " + util::N(root));
    if (have.empty()) have = own;

    std::string json;
    J list;
    ReleaseAsset rel;
    bool newer = false;
    if (!HttpGet("https://api.github.com/repos/patatties/" + std::string(s.repo) + "/releases?per_page=20", &json,
                 4u << 20, kGithubJson) ||
        !ParseJson(json, &list)) {
        if (have == own) return *msg = "no answer from GitHub", false;
        Log("no answer from GitHub, applying the kept version " + have);
    } else {
        newer = G2Pick(list, have, s, &rel);
    }
    bool created = false;
    std::string storedVer;
    if (newer) {
        std::string prefix = "https://github.com/patatties/" + std::string(s.repo) + "/releases/download/";
        if (rel.url.compare(0, prefix.size(), prefix) != 0) return *msg = "unexpected download address " + rel.url, false;
        Log(have + " -> " + rel.version + ", download " + rel.url);
        std::string zip;
        if (!HttpGet(rel.url, &zip, kMaxZip, nullptr, Span(progress, 0, 30))) return *msg = "download failed", false;
        if (!rel.sha.empty()) {
            std::string hex = ShaHex(zip);
            if (hex != rel.sha) return *msg = "SHA-256 does not match GitHub", Log(*msg + ": " + hex), false;
            Log("SHA-256 matches GitHub");
        } else {
            Log("GitHub gave no digest; only the contents of the zip were checked");
        }
        std::vector<ZFile> files;
        if (!ZipRead(zip, &files, [](const std::string& n) { return n.size() < 64 && NameAllowed(n) ? 1 : 0; }))
            return *msg = "the download is not a usable zip", false;
        bool dllOk = false;
        for (const auto& f : files)
            if (IEq(f.name, s.dll)) dllOk = DllOk(f.data, s.marker, rel.version);
        if (!dllOk) return *msg = "the zip has no " + std::string(s.dll) + " of version " + rel.version, false;
        if (!G2CacheStore(root, rel.version, files, s, &created)) return *msg = "cannot keep the update", false;
        storedVer = rel.version;
    }
    progress(30);
    std::string use = G2CacheBest(root, own, s);
    if (use.empty()) return *msg = "already up to date (" + own + ")", true;
    Log("rewriting the exe to " + use);
    std::string why;
    if (!G2Rewrite(g.exe, root, use, s, [&](int p) { progress(30 + p * 70 / 100); }, &why)) {
        if (created) RemoveTree(root + L"\\" + util::W(storedVer));  // all or nothing
        Log(why);
        return *msg = why, false;
    }
    Log(util::N(g.exe) + " is now " + s.repo + " " + use);
    *msg = "updated to " + use;
    return true;
}

// ================================================================ Generals (ZHOPAK01)

#pragma pack(push, 1)
struct ZEntry {
    uint64_t data_off, size, name_off;
    uint32_t name_len, flags;
};
struct ZFooter {
    char magic[8];
    uint64_t entries;
    uint32_t count, flags;
    uint64_t stub_size;
    char version[32];
};
#pragma pack(pop)
static_assert(sizeof(ZEntry) == 32 && sizeof(ZFooter) == 64, "zho pak layout");

constexpr uint32_t kZhoMod = 0x2, kZhoLauncher = 0x4;
const char kGeneralsExe[] = "generalszh.exe";

struct ZPak {
    File f;
    ZFooter ft{};
    std::vector<ZEntry> ent;
    std::vector<std::string> name;
    bool Open(const std::wstring& path) {
        if (!f.Open(path) || f.size < sizeof ft || !f.Read(f.size - sizeof ft, &ft, sizeof ft) ||
            memcmp(ft.magic, "ZHOPAK01", 8))
            return false;
        ft.version[31] = 0;
        uint64_t table = (uint64_t)ft.count * sizeof(ZEntry);
        if (ft.count > 100000 || ft.entries + table + sizeof ft != f.size) return false;
        ent.resize(ft.count);
        if (ft.count && !f.Read(ft.entries, ent.data(), (size_t)table)) return false;
        name.resize(ft.count);
        for (uint32_t i = 0; i < ft.count; i++) {
            const ZEntry& e = ent[i];
            if (e.name_len == 0 || e.name_len >= MAX_PATH || e.data_off + e.size > ft.entries ||
                e.name_off + e.name_len > ft.entries || !f.ReadStr(e.name_off, e.name_len, &name[i]))
                return false;
        }
        return true;
    }
    int Find(const std::string& n) const {
        for (uint32_t i = 0; i < ft.count; i++)
            if (IEq(name[i], n)) return (int)i;
        return -1;
    }
};

std::wstring GeneralsProfile() { return ProfileRoot() + L"\\Command and Conquer Generals Zero Hour"; }

// update_pak_ok: right version, our game exe inside, only our own (ZHO_PAK_MOD) files
bool ZUpdateOk(const std::wstring& path, const std::string& version) {
    ZPak p;
    if (!p.Open(path)) return false;
    bool ok = version == p.ft.version && p.ft.stub_size == 0 && p.Find(kGeneralsExe) >= 0;
    for (uint32_t i = 0; ok && i < p.ft.count; i++)
        if (!(p.ent[i].flags & kZhoMod)) ok = false;
    return ok;
}

// best_kept: <root>\<version>.pak, the newest above `above`
std::string ZBestKept(const std::wstring& root, const std::string& above) {
    std::string best;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((root + L"\\*.pak").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return best;
    do {
        std::string n = util::N(fd.cFileName);
        if (n.size() <= 4) continue;
        std::string v = n.substr(0, n.size() - 4);
        if (!VerOk(v) || CmpAll(v, above) <= 0 || (!best.empty() && CmpAll(v, best) <= 0)) continue;
        best = v;
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return best;
}

// rewrite_thread: the update's launcher (or ours), our files with the update's over them, EA's as they are
bool ZRewrite(const std::wstring& exe, const std::wstring& updPath, const Progress& progress, std::string* why) {
    ZPak s, u;
    if (!s.Open(exe) || !u.Open(updPath)) return *why = "pak not readable", false;
    if (!FreeSpace(exe, s.f.size + (256u << 20), why)) return false;
    std::wstring neu = exe + L".zho-new";
    std::wstring old = exe + L"." + std::to_wstring(GetCurrentProcessId()) + L".zho-old";
    WIN32_FILE_ATTRIBUTE_DATA a;
    if (GetFileAttributesExW(neu.c_str(), GetFileExInfoStandard, &a)) {
        FILETIME now;
        GetSystemTimeAsFileTime(&now);
        ULARGE_INTEGER t0{{a.ftLastWriteTime.dwLowDateTime, a.ftLastWriteTime.dwHighDateTime}},
            t1{{now.dwLowDateTime, now.dwHighDateTime}};
        if (t1.QuadPart - t0.QuadPart > 36000000000ULL) DeleteFileW(neu.c_str());
    }
    Out out;
    if (!out.Create(neu, CREATE_NEW))
        return *why = "cannot create " + util::N(neu) + " (error " + Err() + "; is something else writing it?)", false;
    uint64_t total = s.f.size ? s.f.size : 1;
    out.tick = [&](uint64_t done) { progress((int)(done * 100 / total)); };
    std::vector<ZEntry> ne;
    std::vector<std::string> nn;
    int ul = -1;
    for (uint32_t i = 0; i < u.ft.count; i++)
        if (u.ent[i].flags & kZhoLauncher) ul = (int)i;
    if (ul >= 0) out.Copy(u.f, u.ent[ul].data_off, u.ent[ul].size);
    else out.Copy(s.f, 0, s.ft.stub_size);
    uint64_t stub = out.pos;
    for (uint32_t i = 0; out.ok && i < s.ft.count; i++) {
        int k = u.Find(s.name[i]);
        if (k < 0 && (s.ent[i].flags & kZhoMod)) continue;  // mod files the update dropped
        const ZPak& src = k >= 0 ? u : s;
        ZEntry e = k >= 0 ? u.ent[k] : s.ent[i];
        uint64_t from = e.data_off;
        e.data_off = out.pos;
        ne.push_back(e);
        nn.push_back(k >= 0 ? u.name[k] : s.name[i]);
        out.Copy(src.f, from, e.size);
    }
    for (uint32_t k = 0; out.ok && k < u.ft.count; k++) {  // the update's new files
        if ((int)k == ul || s.Find(u.name[k]) >= 0) continue;
        ZEntry e = u.ent[k];
        e.data_off = out.pos;
        ne.push_back(e);
        nn.push_back(u.name[k]);
        out.Copy(u.f, u.ent[k].data_off, u.ent[k].size);
    }
    for (size_t i = 0; out.ok && i < ne.size(); i++) {
        ne[i].name_off = out.pos;
        ne[i].name_len = (uint32_t)nn[i].size();
        out.Put(nn[i].data(), nn[i].size());
    }
    ZFooter ft = s.ft;
    ft.entries = out.pos;
    ft.count = (uint32_t)ne.size();
    ft.stub_size = stub;
    memset(ft.version, 0, sizeof ft.version);
    snprintf(ft.version, sizeof ft.version, "%s", u.ft.version);
    if (out.ok && !ne.empty()) out.Put(ne.data(), ne.size() * sizeof(ZEntry));
    if (out.ok) out.Put(&ft, sizeof ft);
    bool ok = out.Finish();
    if (ok) {
        ZPak chk;
        ok = chk.Open(neu) && chk.ft.count == ne.size() && !strcmp(chk.ft.version, u.ft.version) &&
             chk.Find(kGeneralsExe) >= 0;
    }
    if (!ok) {
        *why = "writing " + util::N(neu) + " failed (error " + Err() + ")";
        DeleteFileW(neu.c_str());
        return false;
    }
    s.f.Close();
    u.f.Close();
    return SwapIn(exe, neu, old, 0, why);
}

bool GeneralsRun(const games::Game& g, const Progress& progress, std::string* msg) {
    std::string own;
    {
        ZPak self;
        if (!self.Open(g.exe)) return *msg = "not a one-file generals.exe (no pak found)", false;
        own = self.ft.version;
        if (self.Find(kGeneralsExe) < 0) return *msg = "generals.exe is damaged", false;
    }
    if (own.empty()) return *msg = "version not found in the exe", false;
    std::wstring root = GeneralsProfile() + L"\\update";
    MkDirs(root);
    std::string have = ZBestKept(root, own);
    Log(util::N(g.file) + ": exe " + own + (have.empty() ? "" : ", kept " + have) + ", profile " + util::N(root));
    if (have.empty()) have = own;

    std::string json;
    J list;
    bool found = false;
    ReleaseAsset rel;
    if (!HttpGet("https://api.github.com/repos/patatties/generals-zero-hour-online/releases?per_page=20", &json,
                 8u << 20, kGithubJson) ||
        !ParseJson(json, &list)) {
        if (have == own) return *msg = "no answer from GitHub", false;
    } else if (list.t == J::Arr) {
        for (const auto& r : list.a) {  // pick_release: every zh-online-<version>.pak, the newest above `have`
            const J* assets = r.Get("assets");
            if (!assets || assets->t != J::Arr) continue;
            for (const auto& a : assets->a) {
                std::string url = a.GetStr("browser_download_url");
                std::string leaf = url.substr(url.find_last_of('/') + 1);
                if (leaf.size() <= 14 || _strnicmp(leaf.c_str(), "zh-online-", 10) ||
                    _stricmp(leaf.c_str() + leaf.size() - 4, ".pak"))
                    continue;
                std::string v = leaf.substr(10, leaf.size() - 14);
                if (!VerOk(v) || CmpAll(v, have) <= 0 || (found && CmpAll(v, rel.version) <= 0)) continue;
                std::string d = a.GetStr("digest");
                rel.version = v;
                rel.url = url;
                rel.sha = d.rfind("sha256:", 0) == 0 && IsHex64(Lower(d.substr(7))) ? Lower(d.substr(7)) : std::string();
                found = true;
            }
        }
    }
    bool created = false;
    std::wstring dst;
    if (found) {
        Log(rel.version + " found (" + rel.url + ")");
        std::string body;
        if (!HttpGet(rel.url, &body, 256u << 20, nullptr, Span(progress, 0, 10))) return *msg = "download failed", false;
        if (!rel.sha.empty()) {
            std::string hex = ShaHex(body);
            if (hex != rel.sha) return Log("SHA-256 " + hex + " is not the one from GitHub " + rel.sha), *msg = "SHA-256 does not match GitHub", false;
        } else {
            Log("no digest from GitHub, only the pak was checked");
        }
        std::wstring tmp = root + L"\\" + util::W(rel.version) + L"." + std::to_wstring(GetCurrentProcessId()) + L".tmp";
        dst = root + L"\\" + util::W(rel.version) + L".pak";
        if (!WriteWhole(tmp, body)) return *msg = "cannot write " + util::N(tmp), false;
        if (!ZUpdateOk(tmp, rel.version)) {
            DeleteFileW(tmp.c_str());
            return *msg = "the download is not a valid zh-online " + rel.version + " pak", false;
        }
        created = !Exists(dst);
        if (!MoveFileExW(tmp.c_str(), dst.c_str(), MOVEFILE_REPLACE_EXISTING)) {
            DeleteFileW(tmp.c_str());
            return *msg = "cannot keep " + util::N(dst) + " (error " + Err() + ")", false;
        }
        Log("kept: " + util::N(dst));
    }
    progress(10);
    std::string use = ZBestKept(root, own);
    std::wstring upath = root + L"\\" + util::W(use) + L".pak";
    if (use.empty() || !ZUpdateOk(upath, use)) return *msg = "already up to date (" + own + ")", true;
    std::string why;
    if (!ZRewrite(g.exe, upath, [&](int p) { progress(10 + p * 90 / 100); }, &why)) {
        if (created) DeleteFileW(dst.c_str());
        Log(why);
        return *msg = why, false;
    }
    Log(util::N(g.exe) + " is now version " + use);
    *msg = "updated to " + use;
    return true;
}

// ================================================================ CoD4 (cod4-online launcher + .dat)

// The archive of CoD4 (.dat, tag "C4OD") and of SWAT 4 (.bin or behind the launcher in the exe, tag "SW4O").
namespace dat {

constexpr uint64_t kAlign = 4096;
struct Entry {
    std::string path;
    uint64_t offset = 0, size = 0;
};

std::string NormalisePath(const std::string& p) {
    std::string out;
    for (char c : p) {
        if (c == '/') c = '\\';
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        if (c == '\\' && !out.empty() && out.back() == '\\') continue;
        out.push_back(c);
    }
    while (out.rfind(".\\", 0) == 0) out.erase(0, 2);
    while (!out.empty() && out.front() == '\\') out.erase(0, 1);
    while (!out.empty() && out.back() == '\\') out.pop_back();
    return out;
}

// The 32 bytes that end at `end`: is that a whole trailer, and where is its index?
bool Trailer(const File& f, uint64_t end, const std::string& tag, uint64_t* io, uint64_t* is) {
    char t[32];
    if (end < 32 || !f.Read(end - 32, t, 32) || memcmp(t, (tag + "IDX1").c_str(), 8) ||
        memcmp(t + 24, (tag + "END1").c_str(), 8))
        return false;
    memcpy(io, t + 8, 8);
    memcpy(is, t + 16, 8);
    return *io < end && *is < end && *io + *is + 32 == end;
}

bool Load(const std::wstring& path, std::vector<Entry>* entries, const std::string& tag = "C4OD") {
    File f;
    if (!f.Open(path) || f.size < 32) return false;
    uint64_t io = 0, is = 0;
    bool found = Trailer(f, f.size, tag, &io, &is);
    if (!found && tag == "SW4O") {  // dat.cpp FindEnd: an interrupted update leaves loose bytes behind the trailer
        const uint64_t chunk = 1u << 20, stop = f.size > 64 * chunk ? f.size - 64 * chunk : 0;
        const std::string mark = tag + "END1";
        std::string buf;
        for (uint64_t hi = f.size; hi > stop && !found;) {
            uint64_t lo = hi - stop > chunk ? hi - chunk : stop;
            if (!f.ReadStr(lo, (size_t)(std::min<uint64_t>(hi + 7, f.size) - lo), &buf)) return false;
            for (size_t p = buf.rfind(mark); p != std::string::npos && !found; p = p ? buf.rfind(mark, p - 1) : std::string::npos)
                found = Trailer(f, lo + p + 8, tag, &io, &is);
            hi = lo;
        }
    }
    if (!found || is > (256u << 20)) return false;
    std::string b;
    if (!f.ReadStr(io, (size_t)is, &b) || b.size() < 4) return false;
    const char *p = b.data(), *e = p + b.size();
    uint32_t count;
    memcpy(&count, p, 4);
    p += 4;
    for (uint32_t i = 0; i < count; i++) {
        if (e - p < 2) return false;
        uint16_t len;
        memcpy(&len, p, 2);
        p += 2;
        if (e - p < len + 16) return false;
        Entry en;
        en.path.assign(p, len);
        p += len;
        memcpy(&en.offset, p, 8);
        memcpy(&en.size, p + 8, 8);
        p += 16;
        if (en.offset + en.size > io) return false;
        entries->push_back(en);
    }
    return true;
}

std::string Serialise(const std::vector<Entry>& entries, uint64_t indexOffset, const std::string& tag) {
    std::string out;
    auto put = [&](const void* v, size_t n) { out.append((const char*)v, n); };
    uint32_t c = (uint32_t)entries.size();
    put(&c, 4);
    for (const auto& e : entries) {
        uint16_t l = (uint16_t)e.path.size();
        put(&l, 2);
        out += e.path;
        put(&e.offset, 8);
        put(&e.size, 8);
    }
    uint64_t is = out.size();
    out += tag + "IDX1";
    put(&indexOffset, 8);
    put(&is, 8);
    out += tag + "END1";
    return out;
}

// pack.cpp AppendToDat: new data blocks plus a whole new index at the end (the old index stays valid until then)
int Append(const std::wstring& datPath, const std::vector<std::pair<std::string, std::wstring>>& files,
           const std::string& tag = "C4OD") {
    std::vector<Entry> entries;
    if (!Load(datPath, &entries, tag)) return 1;
    HANDLE out = CreateFileW(datPath.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                             FILE_ATTRIBUTE_NORMAL, nullptr);
    if (out == INVALID_HANDLE_VALUE) return 2;
    LARGE_INTEGER end{}, zero{};
    GetFileSizeEx(out, &end);
    SetFilePointerEx(out, zero, nullptr, FILE_END);
    uint64_t pos = (uint64_t)end.QuadPart;
    auto pad = [&]() {
        uint64_t rem = pos % kAlign;
        if (!rem) return;
        std::vector<char> zeros((size_t)(kAlign - rem), 0);
        DWORD w;
        ::WriteFile(out, zeros.data(), (DWORD)zeros.size(), &w, nullptr);
        pos += zeros.size();
    };
    for (const auto& f : files) {
        pad();
        std::string data = ReadWhole(f.second);
        WIN32_FILE_ATTRIBUTE_DATA fa{};
        if (!GetFileAttributesExW(f.second.c_str(), GetFileExInfoStandard, &fa)) return CloseHandle(out), 3;
        uint64_t size = ((uint64_t)fa.nFileSizeHigh << 32) | fa.nFileSizeLow;
        DWORD w = 0;
        if (data.size() != size || (size && !(::WriteFile(out, data.data(), (DWORD)size, &w, nullptr) && w == size)))
            return CloseHandle(out), 4;
        std::string rel = NormalisePath(f.first);
        auto it = std::find_if(entries.begin(), entries.end(), [&](const Entry& e) { return e.path == rel; });
        if (it != entries.end()) {
            it->offset = pos;
            it->size = size;
        } else {
            entries.push_back({rel, pos, size});
        }
        pos += size;
    }
    pad();
    std::string idx = Serialise(entries, pos, tag);
    DWORD written = 0;
    BOOL ok = ::WriteFile(out, idx.data(), (DWORD)idx.size(), &written, nullptr);
    FlushFileBuffers(out);
    CloseHandle(out);
    return ok && written == idx.size() ? 0 : 5;
}

}  // namespace dat

std::wstring Cod4Profile() { return ProfileRoot() + L"\\Call of Duty 4 - Modern Warfare"; }

std::wstring DatPathOf(const std::wstring& exe) { return exe.substr(0, exe.find_last_of(L'.')) + L".dat"; }

bool SafeAssetName(const std::string& s) {
    if (s.empty() || s.size() > 128) return false;
    for (char c : s)
        if (!(isalnum((unsigned char)c) || c == '.' || c == '-' || c == '_')) return false;
    return true;
}

struct Cod4Manifest {
    std::string version;
    struct F { std::string sha, path, asset; uint64_t size = 0; };
    std::vector<F> files;
    std::string lVersion, lSha, lAsset;
    uint64_t lSize = 0;
    std::string xVersion, xSha, xName, xPath;
    uint64_t xSize = 0;
    struct XF { std::string sha, dir, name, path; uint64_t size = 0; };
    std::vector<XF> xfiles;
};

// update.cpp FetchManifest
bool Cod4Parse(const std::string& text, Cod4Manifest* m) {
    std::istringstream in(text);
    std::string line;
    auto ghPath = [](const std::string& p) {
        return p.rfind("/callofduty4x/CoD4x_Client_pub/releases/download/", 0) == 0 && p.find("..") == std::string::npos &&
               p.find_first_of(" ?#%\\") == std::string::npos;
    };
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        std::istringstream ls(line);
        std::string kind;
        ls >> kind;
        if (kind == "version") {
            ls >> m->version;
        } else if (kind == "file") {
            Cod4Manifest::F f;
            ls >> f.sha >> f.size >> f.path >> f.asset;
            f.path = dat::NormalisePath(f.path);
            if (f.sha.size() == 64 && f.path.rfind("__mod__\\", 0) == 0 && f.path.find("..") == std::string::npos &&
                SafeAssetName(f.asset))
                m->files.push_back(f);
        } else if (kind == "cod4x") {
            Cod4Manifest c;
            ls >> c.xVersion >> c.xSha >> c.xSize >> c.xName >> c.xPath;
            if (c.xSha.size() == 64 && c.xSize > 0 && SafeAssetName(c.xName) && SafeAssetName(c.xVersion) && ghPath(c.xPath))
                m->xVersion = c.xVersion, m->xSha = c.xSha, m->xSize = c.xSize, m->xName = c.xName, m->xPath = c.xPath;
        } else if (kind == "cod4xfile") {
            Cod4Manifest::XF c;
            std::string rel;
            ls >> c.sha >> c.size >> rel >> c.path;
            rel = dat::NormalisePath(rel);
            size_t slash = rel.find('\\');
            if (slash != std::string::npos) c.dir = rel.substr(0, slash), c.name = rel.substr(slash + 1);
            if (c.sha.size() == 64 && c.size > 0 && (c.dir == "zone" || c.dir == "main") && SafeAssetName(c.name) &&
                ghPath(c.path))
                m->xfiles.push_back(c);
        } else if (kind == "launcher") {
            std::string v, sha, asset;
            uint64_t size = 0;
            ls >> v >> sha >> size >> asset;
            if (!v.empty() && sha.size() == 64 && size > 0 && SafeAssetName(asset))
                m->lVersion = v, m->lSha = sha, m->lSize = size, m->lAsset = asset;
        }
    }
    return !m->version.empty();
}

// COD4ONLINE_VERSION as the launcher carries it: "**Feedback** (launcher v<version>)"
std::string Cod4LauncherVersion(const std::wstring& exe) {
    std::string b = ReadWhole(exe, 64u << 20);
    size_t k = b.find("(launcher v");
    if (k == std::string::npos) return {};
    size_t v = k + 11, n = 0;
    while (v + n < b.size() && n < 32 && (isalnum((unsigned char)b[v + n]) || b[v + n] == '.' || b[v + n] == '-')) n++;
    return b.substr(v, n);
}

// brand.cpp BrandWithIcon: the icon of the user's own iw3mp.exe into the launcher
struct IconCopy {
    HANDLE update;
    bool groupDone = false;
};
BOOL CALLBACK CopyIconRes(HMODULE mod, LPCWSTR type, LPWSTR name, LONG_PTR param) {
    auto* c = reinterpret_cast<IconCopy*>(param);
    HRSRC r = FindResourceW(mod, name, type);
    if (!r) return TRUE;
    HGLOBAL g = LoadResource(mod, r);
    void* data = LockResource(g);
    DWORD size = SizeofResource(mod, r);
    if (!data || !size) return TRUE;
    if (type == RT_GROUP_ICON) {
        if (c->groupDone) return TRUE;
        c->groupDone = true;
        UpdateResourceW(c->update, RT_GROUP_ICON, MAKEINTRESOURCEW(1), MAKELANGID(LANG_NEUTRAL, SUBLANG_NEUTRAL), data, size);
    } else {
        UpdateResourceW(c->update, RT_ICON, name, MAKELANGID(LANG_NEUTRAL, SUBLANG_NEUTRAL), data, size);
    }
    return TRUE;
}
int BrandWithIcon(const std::wstring& src, const std::wstring& target) {
    HMODULE m = LoadLibraryExW(src.c_str(), nullptr, LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE);
    if (!m) return 2;
    HANDLE up = BeginUpdateResourceW(target.c_str(), FALSE);
    if (!up) return FreeLibrary(m), 3;
    IconCopy c{up};
    EnumResourceNamesW(m, RT_ICON, CopyIconRes, (LONG_PTR)&c);
    EnumResourceNamesW(m, RT_GROUP_ICON, CopyIconRes, (LONG_PTR)&c);
    FreeLibrary(m);
    if (!c.groupDone) return EndUpdateResourceW(up, TRUE), 4;
    return EndUpdateResourceW(up, FALSE) ? 0 : 5;
}

bool FileHasHash(const std::wstring& path, uint64_t size, const std::string& sha) {
    std::string have = ReadWhole(path, 256u << 20);
    return have.size() == size && ShaHex(have) == sha;
}

bool Cod4Run(const games::Game& g, const Progress& progress, std::string* msg) {
    std::wstring myGames = Cod4Profile();
    MkDirs(myGames);
    std::string text;
    Cod4Manifest m;
    if (!HttpGet("https://github.com/patatties/call-of-duty-4-online/releases/latest/download/mod-manifest.txt", &text, 64 * 1024,
                 nullptr) ||
        !Cod4Parse(text, &m))
        return *msg = "no update information from GitHub", false;
    const std::string kAsset = "https://github.com/patatties/call-of-duty-4-online/releases/latest/download/";
    progress(5);

    // 1. the launcher (SelfUpdate: when the release's version differs from this launcher's)
    std::string local = Cod4LauncherVersion(g.exe), launcher;
    bool needLauncher = !m.lVersion.empty() && m.lVersion != local && local.find("-dev") == std::string::npos;
    Log("CoD4: launcher " + (local.empty() ? std::string("?") : local) + ", release " + m.lVersion + ", mod " + m.version);
    if (needLauncher) {
        if (!HttpGet(kAsset + m.lAsset, &launcher, 64u << 20, nullptr, Span(progress, 5, 40, m.lSize)) ||
            launcher.size() != m.lSize || ShaHex(launcher) != m.lSha)
            return *msg = "launcher download failed or its hash is wrong", false;
    }
    // 2. mod files in the .dat (ApplyMod): only what differs, all or nothing
    std::wstring datPath = DatPathOf(g.exe);
    if (!Exists(datPath)) return *msg = "the .dat next to the exe is missing", false;
    if (CloudOnly(datPath)) return *msg = "the .dat is only online in OneDrive", false;
    std::vector<dat::Entry> index;
    if (!dat::Load(datPath, &index)) return *msg = "the .dat cannot be read", false;
    File datFile;
    datFile.Open(datPath);
    struct ModBytes {
        std::string path, asset, data;
    };
    std::vector<ModBytes> mods;
    for (const auto& f : m.files) {
        const dat::Entry* e = nullptr;
        for (const auto& x : index)
            if (x.path == f.path) e = &x;
        std::string cur;
        if (e && e->size == f.size && e->size <= (256u << 20) && datFile.ReadStr(e->offset, (size_t)e->size, &cur) &&
            ShaHex(cur) == f.sha)
            continue;
        std::string body;
        if (!HttpGet(kAsset + f.asset, &body, 64u << 20, nullptr) || body.size() != f.size || ShaHex(body) != f.sha)
            return *msg = "download failed or its hash is wrong: " + f.asset, false;
        mods.push_back({f.path, f.asset, body});
    }
    datFile.Close();
    progress(60);
    // 3. CoD4x (ApplyCod4x), when launcher.ini does not switch it off
    std::string ini = ReadWhole(myGames + L"\\launcher.ini", 1 << 20);
    bool cod4x = true;
    {
        std::istringstream li(ini);
        std::string l;
        while (std::getline(li, l)) {
            while (!l.empty() && (l.back() == '\r' || l.back() == ' ')) l.pop_back();
            if (l.rfind("cod4x=", 0) == 0) cod4x = l.substr(6) != "0";
        }
    }
    std::string xdll;
    std::vector<std::pair<std::vector<std::wstring>, std::string>> xwrites;  // targets, bytes
    std::vector<std::wstring> xdeletes;
    bool xdllNeeded = false;
    if (cod4x && !m.xName.empty()) {
        std::wstring dll = myGames + L"\\cod4x\\" + util::W(m.xName);
        if (!FileHasHash(dll, m.xSize, m.xSha)) {
            if (!HttpGet("https://github.com" + m.xPath, &xdll, 64u << 20, nullptr) || xdll.size() != m.xSize ||
                ShaHex(xdll) != m.xSha)
                return *msg = "CoD4x download failed or its hash is wrong", false;
            xdllNeeded = true;
        }
        for (const auto& f : m.xfiles) {
            std::wstring rel = util::W(f.dir) + L"\\" + util::W(f.name);
            std::vector<std::wstring> targets = {myGames + L"\\cod4x\\CallofDuty4MW\\" + rel};
            if (f.dir == "zone") targets.push_back(myGames + L"\\" + rel);
            else if (FileHasHash(myGames + L"\\" + rel, f.size, f.sha)) xdeletes.push_back(myGames + L"\\" + rel);
            bool current = true;
            for (const auto& t : targets) current = current && FileHasHash(t, f.size, f.sha);
            if (current) continue;
            std::string body;
            if (!HttpGet("https://github.com" + f.path, &body, 64u << 20, nullptr) || body.size() != f.size ||
                ShaHex(body) != f.sha)
                return *msg = "CoD4x file failed or its hash is wrong: " + f.name, false;
            xwrites.emplace_back(targets, body);
        }
    }
    progress(80);

    // apply: the exe first (with the game icon), then the .dat; a failing .dat puts the old exe back
    std::wstring exe = g.exe, fresh = exe + L".new", old = exe + L".old";
    bool swapped = false;
    if (needLauncher) {
        if (!WriteWhole(fresh, launcher)) return *msg = "cannot write the new launcher next to the old one", false;
        std::wstring icon = myGames + L"\\cache\\iw3mp.exe";
        if (Exists(icon) && BrandWithIcon(icon, fresh) != 0) Log("setting the icon failed, the launcher works without the CoD icon");
        DeleteFileW(old.c_str());
        if (!MoveFileExW(exe.c_str(), old.c_str(), MOVEFILE_REPLACE_EXISTING)) {
            DeleteFileW(fresh.c_str());
            return *msg = "cannot rename the launcher (error " + Err() + ")", false;
        }
        if (!MoveFileExW(fresh.c_str(), exe.c_str(), MOVEFILE_REPLACE_EXISTING)) {
            MoveFileExW(old.c_str(), exe.c_str(), MOVEFILE_REPLACE_EXISTING);
            DeleteFileW(fresh.c_str());
            return *msg = "cannot put the new launcher in place", false;
        }
        swapped = true;
        Log("launcher updated from " + local + " to " + m.lVersion);
    }
    if (!mods.empty()) {
        std::wstring staging = myGames + L"\\update-staging";
        MkDirs(staging);
        std::vector<std::pair<std::string, std::wstring>> toAppend;
        bool ok = true;
        for (const auto& md : mods) {
            std::wstring file = staging + L"\\" + util::W(md.asset);
            ok = ok && WriteWhole(file, md.data);
            toAppend.emplace_back(md.path, file);
        }
        int rc = ok ? dat::Append(datPath, toAppend) : 9;
        for (const auto& f : toAppend) DeleteFileW(f.second.c_str());
        if (rc != 0) {
            if (swapped) {
                MoveFileExW(exe.c_str(), fresh.c_str(), MOVEFILE_REPLACE_EXISTING);
                MoveFileExW(old.c_str(), exe.c_str(), MOVEFILE_REPLACE_EXISTING);
                DeleteFileW(fresh.c_str());
            }
            return *msg = "updating the .dat failed (code " + std::to_string(rc) + ")", false;
        }
        Log(std::to_string(mods.size()) + " mod file(s) added to the .dat");
    }
    if (swapped && !DeleteFileW(old.c_str())) Log("the old launcher stays as .old (the launcher cleans it up)");
    if (cod4x && !m.xName.empty()) {
        std::wstring dir = myGames + L"\\cod4x";
        MkDirs(dir);
        if (xdllNeeded && !WriteWhole(dir + L"\\" + util::W(m.xName), xdll)) Log("CoD4x could not be kept");
        WriteWhole(dir + L"\\pinned.txt", m.xSha + " " + m.xName + " " + m.xVersion + "\n");
        for (const auto& d : xdeletes) DeleteFileW(d.c_str());
        for (const auto& w : xwrites)
            for (const auto& t : w.first) {
                MkDirs(t.substr(0, t.find_last_of(L'\\')));
                if (!WriteWhole(t, w.second)) Log("cannot write " + util::N(t));
            }
    }
    WriteWhole(myGames + L"\\mod-version.txt", m.version);
    *msg = "updated to " + m.version;
    return true;
}

// ================================================================ SWAT 4 (swat-4-online: one exe, or exe + .bin)

constexpr uint64_t kSwatHead = 4u << 20;  // dat.h kHeadSize: the launcher's part of a one-file exe, zero padded

std::wstring Swat4Profile() { return ProfileRoot() + L"\\SWAT 4"; }

bool Swat4Single(const std::wstring& exe) {
    std::vector<dat::Entry> e;
    return dat::Load(exe, &e, "SW4O");
}
// The file that holds the game: the exe itself, or "<exe name>.bin" next to it.
std::wstring Swat4Container(const std::wstring& exe) {
    return Swat4Single(exe) ? exe : exe.substr(0, exe.find_last_of(L'.')) + L".bin";
}

// SWAT4ONLINE_VERSION in the launcher and in swat4online.dll: the only "<n>.<n>.<n>" that is a text of its own (zero
// bytes on both sides). More than one different: not sure, so "".
std::string Swat4VersionIn(const std::string& b) {
    auto digit = [](char c) { return c >= '0' && c <= '9'; };
    std::string found;
    for (size_t i = 1; i + 5 < b.size(); ++i) {
        if (b[i - 1] != 0 || !digit(b[i])) continue;
        size_t j = i;
        while (j < b.size() && j - i < 12 && (digit(b[j]) || b[j] == '.')) ++j;
        if (j >= b.size() || b[j] != 0) continue;
        std::string v = b.substr(i, j - i);
        int dots = (int)std::count(v.begin(), v.end(), '.');
        if (dots == 2 && digit(v.back()) && v.find("..") == std::string::npos && v != found) {
            if (!found.empty()) return {};
            found = v;
        }
        i = j;
    }
    return found;
}

std::string Swat4LauncherVersion(const std::wstring& exe) {
    File f;
    std::string head;
    if (!f.Open(exe) || !f.ReadStr(0, (size_t)std::min(f.size, kSwatHead), &head)) return {};
    return Swat4VersionIn(head);
}

// The launcher and the mod each have a version; an update is due when either is behind, so the older one counts.
std::string Swat4LocalVersion(const std::wstring& exe) {
    std::string own = Swat4LauncherVersion(exe);
    std::wstring bin = Swat4Container(exe);
    std::vector<dat::Entry> index;
    if (own.empty() || !Exists(bin) || CloudOnly(bin) || !dat::Load(bin, &index, "SW4O")) return own;
    File f;
    f.Open(bin);
    std::string dll;
    for (const auto& e : index)
        if (e.path == "__mod__\\swat4online.dll" && e.size < (64u << 20) && f.ReadStr(e.offset, (size_t)e.size, &dll)) {
            std::string mod = Swat4VersionIn(dll);
            if (!mod.empty() && games::CompareVersions(mod, own) < 0) return mod;
        }
    return own;
}

// pack.cpp ReplaceHead, through a handle nobody else shares. The old bytes go back when writing fails.
bool Swat4WriteHead(HANDLE h, const std::string& head, const std::string& before) {
    auto put = [h](const std::string& d) {
        LARGE_INTEGER zero{};
        DWORD w = 0;
        return SetFilePointerEx(h, zero, nullptr, FILE_BEGIN) && ::WriteFile(h, d.data(), (DWORD)d.size(), &w, nullptr) &&
               w == d.size() && FlushFileBuffers(h);
    };
    if (put(head)) return true;
    put(before);
    return false;
}

bool Swat4Run(const games::Game& g, const Progress& progress, std::string* msg) {
    const std::wstring home = Swat4Profile(), stage = home + L"\\update-staging", bin = Swat4Container(g.exe);
    const bool single = bin == g.exe;
    // The launcher has ended by then: the game itself runs from its cache.
    for (const wchar_t* p : {L"\\cache\\Content\\System\\Swat4.exe", L"\\cache\\ContentExpansion\\System\\Swat4X.exe"})
        if (RunningFrom(home + p)) return *msg = "the game is still running: close it first", false;
    std::vector<dat::Entry> index;
    if (!dat::Load(bin, &index, "SW4O")) return *msg = "the game data cannot be read", false;
    if (single)
        for (const auto& e : index)
            if (e.offset < kSwatHead) return *msg = "not a one-file SWAT 4 exe", false;

    std::string text;
    Cod4Manifest m;  // the same lines as CoD4's: version, file, launcher
    const std::string kAsset = "https://github.com/patatties/swat-4-online/releases/latest/download/";
    if (!HttpGet(kAsset + "mod-manifest.txt", &text, 64 * 1024, nullptr) || !Cod4Parse(text, &m))
        return *msg = "no update information from GitHub", false;
    progress(5);
    const std::string local = Swat4LauncherVersion(g.exe);
    if (local.empty()) return *msg = "the version of this exe is unknown", false;
    Log("SWAT 4: launcher " + local + ", release " + m.lVersion + ", mod " + m.version + (single ? ", one exe" : ", exe + .bin"));
    if (games::CompareVersions(m.version, local) < 0) return *msg = "already newer than the newest release", true;

    // 1. Download and check everything that differs.
    std::string launcher;
    const bool needLauncher = !m.lVersion.empty() && games::CompareVersions(local, m.lVersion) < 0;
    if (needLauncher && (!HttpGet(kAsset + m.lAsset, &launcher, 64u << 20, nullptr, Span(progress, 5, 45, m.lSize)) ||
                         launcher.size() != m.lSize || ShaHex(launcher) != m.lSha))
        return *msg = "launcher download failed or its hash is wrong", false;
    File data;
    if (!data.Open(bin)) return *msg = "the game data cannot be read", false;
    MkDirs(stage);
    struct Cleanup {
        std::wstring dir;
        ~Cleanup() { RemoveTree(dir); }
    } cleanup{stage};
    std::vector<std::pair<std::string, std::wstring>> files;
    for (const auto& f : m.files) {
        std::string body;
        bool same = false;
        for (const auto& e : index)
            if (e.path == f.path && e.size == f.size && e.size <= (256u << 20) &&
                data.ReadStr(e.offset, (size_t)e.size, &body) && ShaHex(body) == f.sha)
                same = true;
        if (same) continue;
        if (!HttpGet(kAsset + f.asset, &body, 64u << 20, nullptr, Span(progress, 45, 75, f.size)) ||
            body.size() != f.size || ShaHex(body) != f.sha)
            return *msg = "download failed or its hash is wrong: " + f.asset, false;
        std::wstring to = stage + L"\\" + util::W(f.asset);
        if (!WriteWhole(to, body)) return *msg = "cannot write to " + util::N(stage), false;
        files.emplace_back(f.path, to);
    }
    // 2. The launcher gets the icon of the user's own game.
    std::string head;
    if (needLauncher) {
        const std::wstring fresh = stage + L"\\launcher.exe", icon = stage + L"\\icon.exe";
        if (!WriteWhole(fresh, launcher)) return *msg = "cannot write to " + util::N(stage), false;
        std::string game;
        for (const auto& e : index)
            if (e.path == "content\\system\\swat4.exe" && e.size <= (256u << 20) &&
                data.ReadStr(e.offset, (size_t)e.size, &game) && WriteWhole(icon, game) && BrandWithIcon(icon, fresh) != 0)
                Log("setting the icon failed, the launcher works without the game's icon");
        head = ReadWhole(fresh);
        if (head.size() < 2 || head.compare(0, 2, "MZ") || (single && head.size() > kSwatHead))
            return *msg = "the new launcher cannot be used", false;
        if (single) head.resize((size_t)kSwatHead, '\0');
    }
    data.Close();
    if (!needLauncher && files.empty()) return *msg = "already up to date", true;
    progress(80);

    // 3. Apply. Nobody else may have the file open (OneDrive or a virus scanner can hold it for a moment).
    HANDLE h = INVALID_HANDLE_VALUE;
    for (int i = 0; i < 20 && h == INVALID_HANDLE_VALUE; ++i) {
        if (i) Sleep(250);
        h = CreateFileW(bin.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    }
    if (h == INVALID_HANDLE_VALUE) return *msg = "the game file is in use: close the game and try again", false;
    LARGE_INTEGER was{};
    GetFileSizeEx(h, &was);
    CloseHandle(h);
    auto undo = [&] {  // everything new is behind the old end of the file
        HANDLE u = CreateFileW(bin.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        bool ok = u != INVALID_HANDLE_VALUE && SetFilePointerEx(u, was, nullptr, FILE_BEGIN) && SetEndOfFile(u);
        if (u != INVALID_HANDLE_VALUE) CloseHandle(u);
        if (!ok) Log("could not take back the added files (SWAT 4 reads past them)");
    };
    if (!files.empty())
        if (int rc = dat::Append(bin, files, "SW4O")) {
            undo();
            return *msg = "updating the game data failed (code " + std::to_string(rc) + ")", false;
        }
    progress(90);
    if (needLauncher && single) {
        std::string before;
        File f;
        bool ok = f.Open(bin) && f.ReadStr(0, (size_t)kSwatHead, &before);
        f.Close();
        h = ok ? CreateFileW(bin.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr) : INVALID_HANDLE_VALUE;
        ok = h != INVALID_HANDLE_VALUE && Swat4WriteHead(h, head, before);
        if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
        if (!ok) {
            undo();
            return *msg = "cannot put the new launcher in place", false;
        }
    } else if (needLauncher) {
        const std::wstring fresh = g.exe + L".new";
        std::string why = "cannot write the new launcher next to the old one";
        if (!WriteWhole(fresh, head) || !SwapIn(g.exe, fresh, g.exe + L".old", MOVEFILE_REPLACE_EXISTING, &why)) {
            undo();
            return *msg = why, false;
        }
    }
    if (!single) WriteWhole(home + L"\\mod-version.txt", m.version);  // as ApplyMod does
    Log("SWAT 4: launcher " + std::string(needLauncher ? "replaced, " : "kept, ") + std::to_string(files.size()) + " mod file(s) added");
    *msg = "updated to " + m.version;
    return true;
}

// ================================================================ CoD2 (cod2-online)

#pragma pack(push, 1)
struct C2Footer {
    uint64_t indexOffset, indexSize;
    uint8_t indexSha[32];
    uint32_t formatVersion, reserved;
    char magic[8];
};
#pragma pack(pop)
static_assert(sizeof(C2Footer) == 64, "cod2 footer");

struct C2File {
    std::string path;
    uint64_t size = 0;
    uint8_t sha[32] = {};
    uint32_t firstChunk = 0;
};
struct C2Chunk {
    uint64_t offset = 0;
    uint32_t csize = 0;
    uint8_t method = 0;
};
struct C2Index {
    uint32_t chunkSize = 0, flags = 0;
    std::string modVersion, args;
    std::vector<C2File> files;
    std::vector<C2Chunk> chunks;
};

struct Rd {
    const uint8_t* p;
    size_t n;
    bool ok = true;
    bool Take(size_t k) { return k <= n || (ok = false); }
    uint32_t U32() {
        if (!Take(4)) return 0;
        uint32_t x = Rd32(p);
        p += 4, n -= 4;
        return x;
    }
    uint64_t U64() {
        uint64_t lo = U32(), hi = U32();
        return lo | hi << 32;
    }
    uint8_t U8() {
        if (!Take(1)) return 0;
        n--;
        return *p++;
    }
    std::string Str() {
        uint32_t l = U32();
        if (!ok || !Take(l)) return {};
        std::string s((const char*)p, l);
        p += l, n -= l;
        return s;
    }
    void Bytes(void* d, size_t k) {
        if (!Take(k)) return;
        memcpy(d, p, k);
        p += k, n -= k;
    }
};

bool C2SafeRel(const std::string& s) {
    if (s.empty() || s[0] == '\\' || s[0] == '/' || s.find(':') != std::string::npos) return false;
    size_t i = 0;
    while (i <= s.size()) {
        size_t j = s.find_first_of("\\/", i);
        if (j == std::string::npos) j = s.size();
        std::string part = s.substr(i, j - i);
        if (part.empty() || part == "." || part == ".." || part.back() == '.' || part.back() == ' ') return false;
        i = j + 1;
    }
    return true;
}

bool C2Parse(const std::string& d, C2Index& ix) {
    Rd r{(const uint8_t*)d.data(), d.size()};
    if (r.U32() != 0x31584449u) return false;
    ix.chunkSize = r.U32();
    ix.flags = r.U32();
    uint32_t nf = r.U32(), nc = r.U32();
    if (!r.ok || ix.chunkSize < 4096 || ix.chunkSize > (64u << 20) || nf > 1000000 || nc > 4000000) return false;
    ix.modVersion = r.Str();
    ix.args = r.Str();
    ix.files.resize(nf);
    ix.chunks.resize(nc);
    for (auto& f : ix.files) {
        f.path = r.Str();
        f.size = r.U64();
        r.Bytes(f.sha, 32);
        f.firstChunk = r.U32();
    }
    for (auto& c : ix.chunks) {
        c.offset = r.U64();
        c.csize = r.U32();
        c.method = r.U8();
    }
    if (!r.ok) return false;
    for (auto& f : ix.files) {
        if (!C2SafeRel(f.path)) return false;
        uint64_t n = (f.size + ix.chunkSize - 1) / ix.chunkSize;
        if ((uint64_t)f.firstChunk + n > nc) return false;
    }
    return true;
}

std::string C2Serialize(const C2Index& ix) {
    std::string v;
    auto p32 = [&](uint32_t x) { v.append((const char*)&x, 4); };
    auto p64 = [&](uint64_t x) { v.append((const char*)&x, 8); };
    auto ps = [&](const std::string& s) { p32((uint32_t)s.size()), v += s; };
    p32(0x31584449u);
    p32(ix.chunkSize);
    p32(ix.flags);
    p32((uint32_t)ix.files.size());
    p32((uint32_t)ix.chunks.size());
    ps(ix.modVersion);
    ps(ix.args);
    for (auto& f : ix.files) {
        ps(f.path);
        p64(f.size);
        v.append((const char*)f.sha, 32);
        p32(f.firstChunk);
    }
    for (auto& c : ix.chunks) {
        p64(c.offset);
        p32(c.csize);
        v.push_back((char)c.method);
    }
    return v;
}

std::string HexB(const uint8_t* p, size_t n) {
    static const char* d = "0123456789abcdef";
    std::string s;
    for (size_t i = 0; i < n; i++) s += d[p[i] >> 4], s += d[p[i] & 15];
    return s;
}

struct C2Payload {
    std::wstring exe;
    uint64_t exeSize = 0;
    C2Footer ft{};
    C2Index ix;
    std::string id;
};

// launcher.cpp OpenPayload
bool C2Open(const std::wstring& exe, C2Payload& p) {
    File f;
    if (!f.Open(exe) || f.size <= sizeof(C2Footer)) return false;
    p.exe = exe;
    p.exeSize = f.size;
    C2Footer& ft = p.ft;
    if (!f.Read(f.size - sizeof ft, &ft, sizeof ft) || memcmp(ft.magic, "COD2ONLP", 8) || ft.formatVersion != 1 ||
        ft.indexSize >= (256u << 20) || ft.indexOffset + ft.indexSize + sizeof ft != f.size)
        return false;
    std::string idx;
    if (!f.ReadStr(ft.indexOffset, (size_t)ft.indexSize, &idx)) return false;
    Sha s;
    s.Update(idx.data(), idx.size());
    uint8_t sha[32];
    s.Final(sha);
    if (memcmp(sha, ft.indexSha, 32) || !C2Parse(idx, p.ix)) return false;
    p.id = HexB(sha, 8);
    return true;
}

uint64_t C2DataStart(const C2Payload& p) {
    uint64_t s = p.ft.indexOffset;
    for (auto& c : p.ix.chunks) s = std::min(s, c.offset);
    return s;
}

// LAUNCHER_VERSION: the VS_FIXEDFILEINFO of the stub (FILEVERSION LAUNCHER_VERSION_NUM)
std::string C2LauncherVersion(const C2Payload& p) {
    uint64_t stub = C2DataStart(p);
    if (stub < 64 || stub > (64u << 20)) return {};
    File f;
    std::string b;
    if (!f.Open(p.exe) || !f.ReadStr(0, (size_t)stub, &b)) return {};
    for (size_t k = b.find("\xBD\x04\xEF\xFE"); k != std::string::npos && k + 16 <= b.size();
         k = b.find("\xBD\x04\xEF\xFE", k + 1)) {
        const uint8_t* q = (const uint8_t*)b.data() + k;
        uint32_t ms = Rd32(q + 8), ls = Rd32(q + 12);
        return std::to_string(ms >> 16) + "." + std::to_string(ms & 0xFFFF) + "." + std::to_string(ls >> 16);
    }
    return {};
}

// RebuildExe: new stub + the same chunk bytes + the index with every chunk offset moved
bool C2Rebuild(const C2Payload& p, const std::string& stub, const std::wstring& out, std::string& newId,
               const Progress& progress, std::string& err) {
    File src;
    if (!src.Open(p.exe)) return err = "cannot read the exe", false;
    uint64_t dataStart = C2DataStart(p);
    if (dataStart < 64 || dataStart > p.ft.indexOffset) return err = "payload not readable", false;
    int64_t delta = (int64_t)stub.size() - (int64_t)dataStart;
    Out o;
    if (!o.Create(out)) return err = "cannot create " + util::N(out) + " (error " + Err() + ")", false;
    uint64_t total = p.ft.indexOffset - dataStart;
    o.tick = [&](uint64_t done) { progress(total ? (int)(done * 100 / total) : 100); };
    o.Put(stub.data(), stub.size());
    o.Copy(src, dataStart, total);
    C2Index ix = p.ix;
    for (auto& c : ix.chunks) c.offset = (uint64_t)((int64_t)c.offset + delta);
    std::string idx = C2Serialize(ix);
    C2Footer nf{};
    nf.indexOffset = (uint64_t)((int64_t)p.ft.indexOffset + delta);
    nf.indexSize = idx.size();
    Sha s;
    s.Update(idx.data(), idx.size());
    s.Final(nf.indexSha);
    nf.formatVersion = 1;
    memcpy(nf.magic, "COD2ONLP", 8);
    o.Put(idx.data(), idx.size());
    o.Put(&nf, sizeof nf);
    if (!o.Finish()) {
        DeleteFileW(out.c_str());
        return err = "writing failed (error " + Err() + ")", false;
    }
    // check like a start would: footer, index hash, same files, first and last chunk bytes
    C2Payload q;
    bool good = C2Open(out, q) && q.ix.files.size() == p.ix.files.size() && q.ft.indexOffset == nf.indexOffset;
    if (good && !p.ix.chunks.empty()) {
        File a, b;
        good = a.Open(p.exe) && b.Open(out);
        for (size_t ci : {(size_t)0, p.ix.chunks.size() - 1}) {
            if (!good) break;
            size_t n = std::min<size_t>(p.ix.chunks[ci].csize, 1 << 20);
            std::string x, y;
            good = a.ReadStr(p.ix.chunks[ci].offset, n, &x) && b.ReadStr(q.ix.chunks[ci].offset, n, &y) && x == y;
        }
    }
    if (!good) {
        DeleteFileW(out.c_str());
        return err = "the rebuilt exe is not valid", false;
    }
    newId = q.id;
    return true;
}

struct ModFile {
    std::string path, sha;
    uint64_t size = 0;
};
struct ModDir {
    std::wstring dir;
    std::string ver, pkg, pkgSha;
    uint64_t pkgSize = 0;
    std::vector<ModFile> files;
};

bool ModPathOk(const std::string& p) {
    std::string l = Lower(p);
    for (char c : l)
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.' || c == '/'))
            return false;
    if (l == "mss32.dll") return true;
    return l.size() > 14 && l.compare(0, 8, "patches/") == 0 && l.compare(l.size() - 6, 6, ".patch") == 0 &&
           l.find('/', 8) == std::string::npos && l.find("..") == std::string::npos;
}

bool ParseModManifest(const std::string& text, ModDir& m) {
    J j;
    if (!ParseJson(text, &j) || j.t != J::Obj) return false;
    const J* fmt = j.Get("format");
    if (!fmt || fmt->t != J::Num || fmt->n != 1) return false;
    std::vector<int> v;
    if (!ParseVer(j.GetStr("version"), v)) return false;
    m.ver = VerStr(v);
    m.pkg = j.GetStr("package");
    m.pkgSha = j.GetStr("package_sha256");
    const J* ps = j.Get("package_size");
    m.pkgSize = ps && ps->t == J::Num && ps->n > 0 ? (uint64_t)ps->n : 0;
    if (m.pkg.empty() || m.pkg.size() > 100 || m.pkg.find_first_of("/\\?#:") != std::string::npos || !IsHex64(m.pkgSha) ||
        !m.pkgSize || m.pkgSize > (64u << 20))
        return false;
    const J* fl = j.Get("files");
    if (!fl || fl->t != J::Arr || fl->a.empty() || fl->a.size() > 16) return false;
    m.files.clear();
    for (const auto& e : fl->a) {
        ModFile f;
        f.path = e.GetStr("path");
        f.sha = e.GetStr("sha256");
        const J* sz = e.Get("size");
        if (!ModPathOk(f.path) || !IsHex64(f.sha) || !sz || sz->t != J::Num || sz->n < 0 || sz->n > (64u << 20))
            return false;
        f.size = (uint64_t)sz->n;
        for (auto& c : f.path)
            if (c == '/') c = '\\';
        for (auto& o : m.files)
            if (IEq(o.path, f.path)) return false;
        m.files.push_back(f);
    }
    return true;
}

bool LoadModDir(const std::wstring& dir, ModDir& m) {
    m = ModDir();
    m.dir = dir;
    if (!ParseModManifest(ReadWhole(dir + L"\\.manifest.json", 1 << 20), m)) return false;
    for (auto& f : m.files) {
        uint64_t sz;
        std::string hx;
        if (!FileSha(dir + L"\\" + util::W(f.path), &sz, &hx) || sz != f.size || hx != f.sha) return false;
    }
    return true;
}

bool ParsePackage(const std::string& d, std::vector<std::pair<std::string, std::string>>& out) {
    if (d.size() < 12 || d.compare(0, 8, "C2MODPK1") != 0) return false;
    size_t i = 8;
    uint32_t n;
    memcpy(&n, d.data() + i, 4);
    i += 4;
    if (n == 0 || n > 16) return false;
    for (uint32_t k = 0; k < n; k++) {
        if (i + 2 > d.size()) return false;
        uint16_t pl;
        memcpy(&pl, d.data() + i, 2);
        i += 2;
        if (!pl || pl > 200 || i + pl + 8 > d.size()) return false;
        std::string path = d.substr(i, pl);
        i += pl;
        uint64_t sz;
        memcpy(&sz, d.data() + i, 8);
        i += 8;
        if (sz > d.size() - i) return false;
        out.emplace_back(path, d.substr(i, (size_t)sz));
        i += (size_t)sz;
    }
    return i == d.size();
}

// update.h FindInstalled: the newest valid mod\<version> above base; prune: stage dirs, invalid and old ones go
bool FindInstalled(const std::wstring& modRoot, const std::string& baseVer, ModDir& best, bool prune) {
    struct Ent {
        std::vector<int> v;
        ModDir m;
    };
    std::vector<Ent> good;
    std::vector<std::wstring> trash;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((modRoot + L"\\*").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || !wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L".."))
                continue;
            std::wstring dir = modRoot + L"\\" + fd.cFileName;
            if (!wcsncmp(fd.cFileName, L".stage-", 7)) {
                trash.push_back(dir);
                continue;
            }
            std::vector<int> v, base;
            if (fd.cFileName[0] == L'.' || !ParseVer(util::N(fd.cFileName), v)) continue;
            ParseVer(baseVer, base);
            Ent e;
            if (VerCmp(v, base) <= 0 || !LoadModDir(dir, e.m) || VerStr(v) != e.m.ver || util::N(fd.cFileName) != e.m.ver) {
                trash.push_back(dir);
                continue;
            }
            e.v = v;
            good.push_back(std::move(e));
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    std::sort(good.begin(), good.end(), [](const Ent& a, const Ent& b) { return VerCmp(a.v, b.v) > 0; });
    for (size_t i = 2; i < good.size(); i++) trash.push_back(good[i].m.dir);
    if (prune)
        for (auto& t : trash) {
            Log("CoD2: removed " + util::N(t));
            RemoveTree(t);
        }
    if (good.empty()) return false;
    best = good[0].m;
    return true;
}

bool AssetUrlOk(const std::string& url) {
    if (url.rfind("https://", 0) != 0) return false;
    std::string host = Lower(url.substr(8, url.find('/', 8) - 8));
    auto ends = [&](const std::string& suf) { return host.size() > suf.size() && EndsWith(host, suf); };
    return host == "github.com" || ends(".github.com") || ends(".githubusercontent.com");
}

std::wstring Cod2Root() { return LocalAppDataRoot() + L"\\CoD2-Online"; }

struct Mutex {
    HANDLE h = nullptr;
    bool held = false;
    Mutex(const std::wstring& name, DWORD ms) {
        h = CreateMutexW(nullptr, FALSE, name.c_str());
        held = h && WaitForSingleObject(h, ms) != WAIT_TIMEOUT;
    }
    ~Mutex() {
        if (held) ReleaseMutex(h);
        if (h) CloseHandle(h);
    }
};

bool Cod2Run(const games::Game& g, const Progress& progress, std::string* msg) {
    C2Payload p;
    if (!C2Open(g.exe, p)) return *msg = "not a one-file CoD2Online.exe (no payload)", false;
    std::wstring cacheRoot = Cod2Root() + L"\\cache", modRoot = Cod2Root() + L"\\mod";
    std::string baseVer = p.ix.modVersion.empty() ? "0" : p.ix.modVersion;
    std::string launcherVer = C2LauncherVersion(p);
    Log("CoD2: launcher " + (launcherVer.empty() ? std::string("?") : launcherVer) + ", payload mod " + baseVer + " (" + p.id +
        ")");

    std::string body;
    J rel;
    if (!HttpGet("https://api.github.com/repos/patatties/cod2-online/releases/latest", &body, 1 << 20,
                 L"Accept: application/vnd.github+json, application/octet-stream, */*\r\n") ||
        !ParseJson(body, &rel) || rel.t != J::Obj)
        return *msg = "no answer from GitHub", false;
    const J* assets = rel.Get("assets");
    if (!assets || assets->t != J::Arr) return *msg = "release without files", false;
    auto assetUrl = [&](const std::string& name) {
        for (const auto& a : assets->a)
            if (a.GetStr("name") == name && AssetUrlOk(a.GetStr("browser_download_url"))) return a.GetStr("browser_download_url");
        return std::string();
    };
    std::string mu = assetUrl("manifest.json"), mtext;
    if (mu.empty() || !HttpGet(mu, &mtext, 256 << 10, nullptr)) return *msg = "manifest.json not available", false;
    J mj;
    if (!ParseJson(mtext, &mj) || mj.t != J::Obj) return *msg = "manifest.json not readable", false;
    progress(3);

    // 1. launcher (LauncherSelfUpdate)
    std::string stub, lver;
    const J* l = mj.Get("launcher");
    if (l && l->t == J::Obj) {
        std::vector<int> v;
        std::string file = l->GetStr("file"), sha = l->GetStr("sha256");
        const J* sz = l->Get("size");
        if (!ParseVer(l->GetStr("version"), v) || file != "CoD2Online-Launcher.exe" || !IsHex64(sha) || !sz ||
            sz->t != J::Num || sz->n < 4096 || sz->n > (32 << 20)) {
            Log("CoD2: launcher in the manifest is not valid");
        } else if (VerNewer(VerStr(v), launcherVer.empty() ? "0" : launcherVer)) {
            lver = VerStr(v);
            std::string eu = assetUrl(file);
            if (eu.empty()) return *msg = "the launcher file is missing from the release", false;
            std::string why;
            if (!FreeSpace(g.exe, p.exeSize + (256ull << 20), &why)) return *msg = why, false;
            if (!HttpGet(eu, &stub, (size_t)sz->n + 1, nullptr, Span(progress, 3, 8, (uint64_t)sz->n)) ||
                stub.size() != (size_t)sz->n || ShaHex(stub) != sha || stub.compare(0, 2, "MZ") != 0)
                return *msg = "launcher download failed or its hash is wrong", false;
            if (stub.size() >= 64 && !memcmp(stub.data() + stub.size() - 8, "COD2ONLP", 8))
                return *msg = "the downloaded launcher carries a payload, refused", false;
        } else {
            Log("CoD2: launcher " + launcherVer + " is up to date (release " + VerStr(v) + ")");
        }
    }

    // 2. mod (UpdateCheck + InstallRelease), staged until the exe is in place
    Mutex lock(L"Local\\CoD2OnlineUpdate", 15000);
    ModDir active;
    bool installed = FindInstalled(modRoot, baseVer, active, true);
    std::string cur = installed ? active.ver : baseVer;
    std::wstring stage;
    ModDir m;
    std::vector<int> tagv;
    ParseVer(rel.GetStr("tag_name"), tagv);
    if (VerNewer(VerStr(tagv), cur)) {
        if (!ParseModManifest(mtext, m)) return *msg = "manifest.json is not valid", false;
        if (VerStr(tagv) != m.ver) return *msg = "manifest version " + m.ver + " is not the tag", false;
        if (VerNewer(m.ver, cur)) {
            std::string pu = assetUrl(m.pkg), pkg;
            if (pu.empty()) return *msg = "package " + m.pkg + " is missing", false;
            if (!HttpGet(pu, &pkg, (size_t)m.pkgSize + 1, nullptr, Span(progress, 8, 12, m.pkgSize)) || pkg.size() != m.pkgSize)
                return *msg = "download of the mod package failed", false;
            if (ShaHex(pkg) != m.pkgSha) return *msg = "SHA-256 of the mod package is wrong", false;
            std::vector<std::pair<std::string, std::string>> ents;
            if (!ParsePackage(pkg, ents) || ents.size() != m.files.size()) return *msg = "the package does not match the manifest", false;
            MkDirs(modRoot);
            stage = modRoot + L"\\.stage-" + util::W(m.ver) + L"-" + std::to_wstring(GetCurrentProcessId());
            RemoveTree(stage);
            MkDirs(stage);
            bool good = true;
            for (auto& f : m.files) {
                const std::string* data = nullptr;
                for (auto& e : ents) {
                    std::string pth = e.first;
                    for (auto& c : pth)
                        if (c == '/') c = '\\';
                    if (IEq(pth, f.path)) data = &e.second;
                }
                if (!data || data->size() != f.size || ShaHex(*data) != f.sha) {
                    good = false;
                    break;
                }
                std::wstring dst = stage + L"\\" + util::W(f.path);
                MkDirs(dst.substr(0, dst.find_last_of(L'\\')));
                good = good && WriteWhole(dst, *data);
            }
            ModDir chk;
            good = good && WriteWhole(stage + L"\\.manifest.json", mtext) && LoadModDir(stage, chk);
            if (!good) {
                RemoveTree(stage);
                return *msg = "the mod files do not match the manifest", false;
            }
            Log("CoD2: mod " + cur + " -> " + m.ver + " staged");
        }
    } else {
        Log("CoD2: mod " + cur + " is up to date (release " + VerStr(tagv) + ")");
    }
    progress(12);
    if (stub.empty() && stage.empty()) return *msg = "already up to date", true;

    // apply: the exe (long copy), then the mod folder; a failing mod rename puts the old exe back
    std::wstring exe = g.exe, neu = exe + L".new", old = exe + L".old";
    std::string newId, oldId = p.id;
    bool swapped = false;
    if (!stub.empty()) {
        std::string err;
        DeleteFileW(neu.c_str());
        if (!C2Rebuild(p, stub, neu, newId, [&](int x) { progress(12 + x * 86 / 100); }, err)) {
            if (!stage.empty()) RemoveTree(stage);
            return *msg = "launcher update failed: " + err, false;
        }
        SetFileAttributesW(old.c_str(), FILE_ATTRIBUTE_NORMAL);
        DeleteFileW(old.c_str());
        if (!MoveFileExW(exe.c_str(), old.c_str(), MOVEFILE_REPLACE_EXISTING)) {
            DeleteFileW(neu.c_str());
            if (!stage.empty()) RemoveTree(stage);
            return *msg = "cannot rename the exe (error " + Err() + ")", false;
        }
        if (!MoveFileExW(neu.c_str(), exe.c_str(), 0)) {
            MoveFileExW(old.c_str(), exe.c_str(), 0);
            DeleteFileW(neu.c_str());
            if (!stage.empty()) RemoveTree(stage);
            return *msg = "cannot put the new exe in place", false;
        }
        swapped = true;
        Log("CoD2: launcher " + launcherVer + " -> " + lver + " (payload id " + oldId + " -> " + newId + ")");
    }
    if (!stage.empty()) {
        std::wstring target = modRoot + L"\\" + util::W(m.ver);
        if (IsDir(target)) RemoveTree(target);
        ModDir out;
        if (!MoveFileExW(stage.c_str(), target.c_str(), 0) || !LoadModDir(target, out)) {
            Log("CoD2: putting the mod folder in place failed (error " + Err() + ")");
            RemoveTree(stage);
            RemoveTree(target);
            if (swapped) {
                MoveFileExW(exe.c_str(), neu.c_str(), MOVEFILE_REPLACE_EXISTING);
                MoveFileExW(old.c_str(), exe.c_str(), MOVEFILE_REPLACE_EXISTING);
                DeleteFileW(neu.c_str());
            }
            return *msg = "the mod update could not be put in place", false;
        }
        Log("CoD2: mod " + m.ver + " installed in " + util::N(target));
        FindInstalled(modRoot, baseVer, active, true);  // prune as the launcher does after an install
    }
    if (swapped) {
        // the extracted game files stay valid: only the chunk offsets changed
        std::wstring oc = cacheRoot + L"\\" + util::W(oldId), nc = cacheRoot + L"\\" + util::W(newId);
        if (IsDir(oc) && !IsDir(nc)) {
            Mutex mtx(L"Local\\CoD2OnlineExtract-" + util::W(oldId), 10000);
            if (mtx.held && MoveFileExW(oc.c_str(), nc.c_str(), 0)) Log("CoD2: cache " + oldId + " kept as " + newId);
            else Log("CoD2: renaming the cache failed: the game unpacks its files again");
        }
        if (!DeleteFileW(old.c_str())) Log("CoD2: the old exe stays as .old (the launcher cleans it up)");
    }
    progress(100);
    *msg = "updated" + std::string(stage.empty() ? "" : " to " + m.ver) + (lver.empty() ? "" : " (launcher " + lver + ")");
    return true;
}

std::string Cod2LocalVersion(const games::Game& g) {
    C2Payload p;
    if (!C2Open(g.exe, p)) return {};
    std::string base = p.ix.modVersion.empty() ? "0" : p.ix.modVersion;
    ModDir best;
    if (FindInstalled(Cod2Root() + L"\\mod", base, best, false)) return best.ver;
    return p.ix.modVersion;
}

// ================================================================ FIFA 98

// Two builds (footer mode): patch (1, ~3 MB, next to an installed FIFA 98; this is the release asset) and full
// (0, the whole game). The release asset never replaces a full build: from 0.4.0 the full build rebuilds itself.

#pragma pack(push, 1)
struct FFooter {
    char magic[8];
    uint64_t entries;
    uint32_t count, mode;
};
#pragma pack(pop)

bool FifaFooter(const std::wstring& exe, FFooter* ft) {
    File f;
    return f.Open(exe) && f.size > sizeof *ft && f.Read(f.size - sizeof *ft, ft, sizeof *ft) && !memcmp(ft->magic, "F98PAK01", 8);
}

// FIFA98.exe 0.3.0 and newer: "--update-only" updates without starting the game (exit 0 up to date/updated,
// 1 failed, 2 updates off). Its ulog text is in the launcher stub at the front of the exe.
bool FifaHasUpdateOnly(const std::wstring& exe) {
    File f;
    if (!f.Open(exe)) return false;
    std::string head;
    if (!f.ReadStr(0, (size_t)std::min<uint64_t>(f.size, 4u << 20), &head)) return false;
    return head.find("--update-only: exit") != std::string::npos;
}

// The version compiled into FIFA98.exe ("" = not found): the first "\0x.y.z\0" in the launcher stub. version.txt is
// no proof, it holds the version of the last FIFA98.exe that ran, which can be another one.
std::string FifaExeVersion(const std::wstring& exe) {
    File f;
    FFooter ft;
    std::string head;
    if (!FifaFooter(exe, &ft) || !f.Open(exe) || !f.ReadStr(0, (size_t)std::min<uint64_t>(f.size, 1u << 20), &head))
        return {};
    for (size_t i = 1; i < head.size(); ++i) {
        if (head[i - 1] != 0 || !isdigit((unsigned char)head[i])) continue;
        size_t e = head.find('\0', i);
        if (e == std::string::npos || e - i > 12) continue;
        int dots = 0;
        bool ok = isdigit((unsigned char)head[e - 1]) != 0;
        for (size_t k = i; k < e && ok; ++k) {
            if (head[k] == '.') ok = ++dots <= 2 && head[k - 1] != '.';
            else ok = isdigit((unsigned char)head[k]) != 0;
        }
        if (ok && dots == 2) return head.substr(i, e - i);
    }
    return {};
}

// "" when UPDATE can work, else why not.
std::string FifaBlocker(const std::wstring& exe) {
    FFooter ft;
    if (!FifaFooter(exe, &ft)) return "not a FIFA 98 Online exe";
    if (ft.mode == 1) return {};
    std::string v = FifaExeVersion(exe);
    if (!v.empty() && Cmp3(v, "0.4.0") >= 0 && FifaHasUpdateOnly(exe)) return {};
    return "Replace it once with the full FIFA 0.4.0+";
}

// Runs "FIFA98.exe --update-only" without a window. -1: could not start or no answer in time.
int FifaUpdateOnly(const std::wstring& exe, const Progress& progress) {
    std::wstring dir = exe.substr(0, exe.find_last_of(L'\\'));
    std::wstring cmd = L"\"" + exe + L"\" --update-only";
    STARTUPINFOW si{};
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    SetEnvironmentVariableW(L"SteamAppId", nullptr);
    SetEnvironmentVariableW(L"SteamGameId", nullptr);
    if (!CreateProcessW(nullptr, &cmd[0], nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, dir.c_str(), &si, &pi)) {
        Log("FIFA 98: --update-only failed to start (" + Err() + ")");
        return -1;
    }
    CloseHandle(pi.hThread);
    DWORD code = (DWORD)-1;
    for (int s = 0; s < 600; ++s) {  // 10 minutes at most (a few MB, then a full build is rewritten)
        if (WaitForSingleObject(pi.hProcess, 1000) == WAIT_OBJECT_0) break;
        if (progress) progress(std::min(90, 5 + s));
    }
    if (WaitForSingleObject(pi.hProcess, 0) == WAIT_OBJECT_0) GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    return (int)code;
}

bool FifaRun(const games::Game& g, const Progress& progress, std::string* msg) {
    std::string block = FifaBlocker(g.exe);
    if (!block.empty()) return *msg = block, false;
    if (FifaHasUpdateOnly(g.exe)) {  // the game's own updater does it, exactly as at its own start
        Log("FIFA 98: " + util::N(g.exe) + " --update-only");
        std::string before = FifaExeVersion(g.exe);
        int code = FifaUpdateOnly(g.exe, progress);
        std::string v = FifaExeVersion(g.exe);
        Log("FIFA 98: --update-only exit " + std::to_string(code) + ", " + before + " -> " + v);
        if (code == 0)
            return *msg = v.empty() ? "up to date" : (v != before ? "updated to " + v : "already up to date (" + v + ")"), true;
        if (code == 2)
            return *msg = "turned off in FIFA 98 (no-update in My Games\\FIFA 98 or FIFA98_NOUPDATE)", false;
        if (code == 1) return *msg = "updating failed (see My Games\\FIFA 98\\logs\\update.log)", false;
        return *msg = "FIFA98.exe --update-only gave no answer", false;
    }
    // Older patch build (before 0.3.0): its self_update, done by TwoFly.
    std::string json;
    J rel;
    if (!HttpGet("https://api.github.com/repos/patatties/fifa98-online/releases/latest", &json, 4u << 20, kGithubJson) ||
        !ParseJson(json, &rel))
        return *msg = "no answer from GitHub", false;
    std::string tag = rel.GetStr("tag_name"), url, digest;
    if (const J* assets = rel.Get("assets"))
        for (const auto& a : assets->a)
            if (a.GetStr("browser_download_url").find("/FIFA98.exe") != std::string::npos) {
                url = a.GetStr("browser_download_url");
                digest = a.GetStr("digest");
                break;
            }
    if (tag.empty() || url.empty()) return *msg = "release without FIFA98.exe", false;
    std::string sha = digest.rfind("sha256:", 0) == 0 ? Lower(digest.substr(7)) : std::string();
    uint64_t sz;
    std::string mine;
    if (!sha.empty() && FileSha(g.exe, &sz, &mine) && mine == sha) return *msg = "already up to date (" + tag + ")", true;
    if (!g.localVersion.empty() && Cmp3(tag, g.localVersion) <= 0)
        return *msg = "already up to date (" + g.localVersion + ", newest " + tag + ")", true;
    Log("FIFA 98: " + g.localVersion + " -> " + tag + ", download " + url);
    std::string exe;
    if (!HttpGet(url, &exe, 64u << 20, nullptr, Span(progress, 0, 90))) return *msg = "download failed", false;
    FFooter nf;
    if (exe.size() < 4096 || (memcpy(&nf, exe.data() + exe.size() - sizeof nf, sizeof nf), memcmp(nf.magic, "F98PAK01", 8)) ||
        nf.mode != 1)
        return *msg = "the download is not a FIFA98.exe (patch build)", false;
    if (!sha.empty() && ShaHex(exe) != sha) return *msg = "SHA-256 does not match GitHub", false;
    std::wstring neu = g.exe + L".new", old = g.exe + L".old";
    if (!WriteWhole(neu, exe)) return *msg = "cannot write next to FIFA98.exe (error " + Err() + ")", false;
    std::string why;
    if (!SwapIn(g.exe, neu, old, MOVEFILE_REPLACE_EXISTING, &why)) return *msg = why, false;
    *msg = "updated to " + (tag[0] == 'v' ? tag.substr(1) : tag);
    return true;
}

// ================================================================ FlatOut 2

// One exe (flatout-2-online spike/pack.h): [starter][slot 0 at 2 MB][slot 1 at 3 MB][files from 4 MB on][table][footer].
// The starter is the small program that runs; a slot holds a newer hook.dll (the online part) than the one in the
// archive, and a starter only uses the slot with its own version. An update (spike/update.h, Write) puts the new
// hook.dll in the slot that is not in use and then the new starter over the first 2 MB. The game files behind it are
// never read or moved, so nothing of the 3 GB is copied. 0.1.0 and 0.1.1 cannot update themselves (no update.h), but
// they have the same 4 MB in front, left empty for this: the update fits them too.

#pragma pack(push, 1)
struct Fo2Entry { char name[48]; uint64_t off, size, hash; uint32_t extract; };
struct Fo2Foot { uint64_t table; uint32_t count, zero; char magic[8]; };
struct Fo2Slot { char magic[8], ver[16]; uint32_t size; uint64_t hash; };
struct Fo2Upd { char magic[8]; uint32_t start, hook; };
#pragma pack(pop)
constexpr uint32_t kFo2Head = 4u << 20, kFo2SlotAt = 2u << 20, kFo2SlotSize = 1u << 20, kFo2SlotMax = kFo2SlotSize - 64;
const char kFo2Mark[] = "FlatOut 2 Online v";  // in hook.dll: the text in the main menu

uint64_t Fo2Hash(const std::string& d) {  // start.cpp Hash
    uint64_t h = 14695981039346656037ull;
    for (unsigned char c : d) h = (h ^ c) * 1099511628211ull;
    return h;
}

// Three numbers, as update.h Ver takes them.
bool Fo2VerOk(const std::string& v) {
    int dots = 0, digits = 0;
    for (char c : v) {
        if (c == '.') {
            if (!digits) return false;
            digits = 0, ++dots;
        } else if (c < '0' || c > '9' || ++digits > 3) {
            return false;
        }
    }
    return dots == 2 && digits && v.size() < 16;
}

// The version compiled into a starter ("" = 0.1.0 or 0.1.1, which carry none): the only "\0x.y.z\0" in it.
std::string Fo2StarterVersion(const std::string& starter) {
    for (size_t i = 1; i < starter.size(); ++i) {
        if (starter[i - 1] || starter[i] < '0' || starter[i] > '9') continue;
        const size_t e = starter.find('\0', i);
        if (e == std::string::npos) break;
        if (e - i < 16 && Fo2VerOk(starter.substr(i, e - i))) return starter.substr(i, e - i);
        i = e;
    }
    return {};
}

std::string Fo2HookVersion(const std::string& dll) {
    const size_t p = dll.find(kFo2Mark);
    if (p == std::string::npos) return {};
    const size_t v = p + sizeof kFo2Mark - 1;
    const std::string s = dll.substr(v, strspn(dll.c_str() + v, "0123456789."));
    return Fo2VerOk(s) ? s : std::string();
}

// How many bytes of a file the PE program at its start takes (0 = not a program).
uint64_t Fo2ProgramSize(const std::string& d) {
    IMAGE_DOS_HEADER dos;
    IMAGE_NT_HEADERS32 nt;
    if (d.size() < sizeof dos) return 0;
    memcpy(&dos, d.data(), sizeof dos);
    if (dos.e_magic != IMAGE_DOS_SIGNATURE || dos.e_lfanew < 0 || (size_t)dos.e_lfanew + sizeof nt > d.size()) return 0;
    memcpy(&nt, d.data() + dos.e_lfanew, sizeof nt);
    if (nt.Signature != IMAGE_NT_SIGNATURE || nt.OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR32_MAGIC) return 0;
    uint64_t end = nt.OptionalHeader.SizeOfHeaders;
    size_t at = (size_t)dos.e_lfanew + offsetof(IMAGE_NT_HEADERS32, OptionalHeader) + nt.FileHeader.SizeOfOptionalHeader;
    for (int i = 0; i < nt.FileHeader.NumberOfSections; ++i, at += sizeof(IMAGE_SECTION_HEADER)) {
        IMAGE_SECTION_HEADER s;
        if (at + sizeof s > d.size()) return 0;
        memcpy(&s, d.data() + at, sizeof s);
        end = std::max<uint64_t>(end, (uint64_t)s.PointerToRawData + s.SizeOfRawData);
    }
    return end;
}

struct Fo2Exe {
    std::vector<Fo2Entry> files;
    std::string starter;                    // the first 2 MB
    std::string starterVer;                 // "" = 0.1.0 or 0.1.1
    std::string version;                    // of what it runs ("" = unknown)
    bool fits = false;                      // has the empty room that an update needs
};

bool Fo2ReadSlot(const File& f, int i, Fo2Slot* s) {  // pack.h ReadSlot
    return f.Read(kFo2SlotAt + (uint64_t)i * kFo2SlotSize, s, sizeof *s) && !memcmp(s->magic, "FO2SLOT1", 8) &&
           s->size <= kFo2SlotMax && !s->ver[15];
}

// full: also the starter and the versions; else only whether this is such a file.
bool Fo2Read(const File& f, Fo2Exe* x, bool full) {
    Fo2Foot t;
    if (f.size < sizeof t || !f.Read(f.size - sizeof t, &t, sizeof t) || memcmp(t.magic, "FO2PACK1", 8) || !t.count ||
        t.count > 32 || t.table > f.size || t.table + (uint64_t)t.count * sizeof(Fo2Entry) + sizeof t != f.size)
        return false;
    x->files.resize(t.count);
    if (!f.Read(t.table, x->files.data(), x->files.size() * sizeof(Fo2Entry))) return false;
    if (!full) return true;
    uint64_t first = t.table;
    for (const auto& e : x->files) first = std::min<uint64_t>(first, e.off);
    if (first < kFo2Head) return f.ReadStr(0, (size_t)std::min<uint64_t>(first, kFo2SlotAt), &x->starter);
    if (!f.ReadStr(0, kFo2SlotAt, &x->starter)) return false;
    const uint64_t program = Fo2ProgramSize(x->starter);
    x->fits = program && program <= kFo2SlotAt;
    x->starterVer = x->fits ? Fo2StarterVersion(x->starter) : std::string();
    x->version = x->starterVer;
    for (const auto& e : x->files) {
        if (!x->version.empty() || strncmp(e.name, "hook.dll", sizeof e.name) || e.size > (32u << 20) || e.off > t.table ||
            e.size > t.table - e.off)
            continue;
        std::string dll;
        if (f.ReadStr(e.off, (size_t)e.size, &dll)) x->version = Fo2HookVersion(dll);
    }
    return true;
}

std::string Fo2Blocker(const std::wstring& exe) {
    File f;
    Fo2Exe x;
    if (!f.Open(exe) || !Fo2Read(f, &x, true)) return "not a one-file exe";
    return x.fits ? std::string() : "This build has no room for an update";
}

std::string Fo2LocalVersion(const std::wstring& exe) {
    File f;
    Fo2Exe x;
    return f.Open(exe) && Fo2Read(f, &x, true) ? x.version : std::string();
}

// Background tests (with TWOFLY_TEST_MODSOURCE): TWOFLY_TEST_FAILAT=<step> fails there, !<step> ends TwoFly there,
// ~<step> waits 6 seconds there. Steps: files, undo, slot-data, slot-head, starter-half, starter, done.
bool Fo2Step(const char* name) {
    if (TestSource().empty()) return true;
    const std::string at = util::N(Env(L"TWOFLY_TEST_FAILAT"));
    if (at == std::string("!") + name) TerminateProcess(GetCurrentProcess(), 99);
    if (at == std::string("~") + name) Sleep(6000);
    if (at != name) return true;
    SetLastError(ERROR_WRITE_FAULT);
    return false;
}

// update.h Put: write, flush, read back.
bool Fo2Put(HANDLE h, uint64_t off, const void* p, size_t n) {
    LARGE_INTEGER l;
    l.QuadPart = (LONGLONG)off;
    DWORD k = 0;
    std::string back(n, '\0');
    if (!SetFilePointerEx(h, l, nullptr, FILE_BEGIN) || !::WriteFile(h, p, (DWORD)n, &k, nullptr) || k != n || !FlushFileBuffers(h))
        return false;
    if (!SetFilePointerEx(h, l, nullptr, FILE_BEGIN) || !ReadFile(h, &back[0], (DWORD)n, &k, nullptr) || k != n) return false;
    if (!memcmp(back.data(), p, n)) return true;
    SetLastError(ERROR_CRC);
    return false;
}

// The exe as the game's own updater opens it: nobody else may write, and a running game does not allow this at all.
bool Fo2OpenWrite(const std::wstring& exe, File* f, int tries) {
    for (int i = 0; i < tries; ++i) {
        if (i) Sleep(250);
        f->Close();
        f->h = CreateFileW(exe.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        LARGE_INTEGER sz;
        if (f->h != INVALID_HANDLE_VALUE && GetFileSizeEx(f->h, &sz)) return f->size = (uint64_t)sz.QuadPart, true;
    }
    return false;
}

// What an update changes, kept in My Games\TwoFly\cache until it is over: the whole exe goes back to what it was when
// something fails, also when the PC stops halfway (the game's own updater has no answer to that one).
//   "FO2UNDO1", exe size, slot number, then the old slot (1 MB), the old and the new starter (2 MB each), SHA-256 of it all
struct Fo2Undo {
    uint64_t size = 0;
    uint32_t slot = 0;
    std::string oldSlot, oldStart, newStart;

    static std::wstring Path(const std::wstring& exe) {
        std::wstring low = exe;
        CharLowerBuffW(&low[0], (DWORD)low.size());
        return util::DataDir() + L"\\cache\\flatout2-" + util::W(ShaHex(util::N(low)).substr(0, 16)) + L".undo";
    }
    bool Save(const std::wstring& path) const {
        std::string d = "FO2UNDO1";
        d.append((const char*)&size, sizeof size).append((const char*)&slot, sizeof slot);
        d += oldSlot + oldStart + newStart;
        d += ShaHex(d);
        MkDirs(path.substr(0, path.find_last_of(L'\\')));
        return WriteWhole(path + L".new", d) && MoveFileExW((path + L".new").c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
    }
    bool Load(const std::wstring& path) {
        const std::string d = ReadWhole(path);
        constexpr size_t at = 8 + sizeof size + sizeof slot, body = at + kFo2SlotSize + 2 * (size_t)kFo2SlotAt;
        if (d.size() != body + 64 || d.compare(0, 8, "FO2UNDO1") || ShaHex(d.data(), body) != d.substr(body)) return false;
        memcpy(&size, d.data() + 8, sizeof size);
        memcpy(&slot, d.data() + 16, sizeof slot);
        oldSlot = d.substr(at, kFo2SlotSize);
        oldStart = d.substr(at + kFo2SlotSize, kFo2SlotAt);
        newStart = d.substr(at + kFo2SlotSize + kFo2SlotAt, kFo2SlotAt);
        return slot < 2;
    }
    bool PutBack(HANDLE h) const {  // the starter first: with the old one the game works again, whatever is in the slot
        return Fo2Put(h, 0, oldStart.data(), oldStart.size()) &&
               Fo2Put(h, kFo2SlotAt + (uint64_t)slot * kFo2SlotSize, oldSlot.data(), oldSlot.size());
    }
};

// An update that was cut off (TwoFly killed, power cut): back to the old version. Only when the first 2 MB are the old
// starter, or a mix of the old and the new one; anything else was written by somebody else in the meantime.
void Fo2Recover(const std::wstring& exe) {
    static std::mutex one;
    std::lock_guard<std::mutex> hold(one);
    const std::wstring path = Fo2Undo::Path(exe);
    if (!Exists(path) || !Exists(exe)) return;
    Fo2Undo u;
    File f;
    if (u.Load(path)) {
        if (CloudOnly(exe) || !Fo2OpenWrite(exe, &f, 1)) return;  // in use: next time
        std::string now;
        if (f.size == u.size && f.ReadStr(0, kFo2SlotAt, &now) && now != u.newStart) {
            bool ours = true;
            for (size_t i = 0; i < now.size() && ours; i += 512)
                ours = !memcmp(&now[i], &u.oldStart[i], 512) || !memcmp(&now[i], &u.newStart[i], 512);
            if (ours) {
                const bool ok = u.PutBack(f.h);
                Log("FlatOut 2: an earlier update was cut off, the old version is " + std::string(ok ? "back" : "NOT back yet (error " + Err() + ")"));
                if (!ok) return;
            }
        }
        f.Close();
    }
    DeleteFileW(path.c_str());
}

// update.h Icon: the icon belongs to the game and is not in the release, so it comes out of the old starter.
struct Fo2Copy {
    HMODULE m;
    HANDLE u;
    bool ok;
};
BOOL CALLBACK Fo2CopyLang(HMODULE m, LPCWSTR type, LPCWSTR name, WORD lang, LONG_PTR p) {
    auto* c = (Fo2Copy*)p;
    HRSRC r = FindResourceExW(m, type, name, lang);
    HGLOBAL g = r ? LoadResource(m, r) : nullptr;
    if (!g || !UpdateResourceW(c->u, type, name, lang, LockResource(g), SizeofResource(m, r))) c->ok = false;
    return TRUE;
}
BOOL CALLBACK Fo2CopyName(HMODULE m, LPCWSTR type, LPWSTR name, LONG_PTR p) {
    EnumResourceLanguagesW(m, type, name, Fo2CopyLang, p);
    return TRUE;
}
bool Fo2Icon(const std::wstring& from, const std::wstring& to) {
    Fo2Copy c = {LoadLibraryExW(from.c_str(), nullptr, LOAD_LIBRARY_AS_DATAFILE), BeginUpdateResourceW(to.c_str(), FALSE), true};
    if (c.m && c.u) {
        EnumResourceNamesW(c.m, RT_ICON, Fo2CopyName, (LONG_PTR)&c);
        EnumResourceNamesW(c.m, RT_GROUP_ICON, Fo2CopyName, (LONG_PTR)&c);
    } else {
        c.ok = false;
    }
    if (c.m) FreeLibrary(c.m);
    if (c.u && !EndUpdateResourceW(c.u, !c.ok)) c.ok = false;
    return c.ok;
}

// The new starter with the icon of the old one, as 2 MB. Without an icon when that fails, like the game does it.
bool Fo2MakeStarter(const std::string& plain, const std::string& old, std::string* out, std::string* why) {
    const std::wstring dir = util::DataDir() + L"\\cache\\flatout2-update", was = dir + L"\\starter-old.exe", neu = dir + L"\\starter-new.exe";
    MkDirs(dir);
    bool ok = WriteWhole(was, old) && Fo2Step("files"), icon = false;
    for (int i = 0; i < 3 && ok && !icon; ++i) {  // a virus scanner can be looking at the new file
        if (i) Sleep(500);
        ok = WriteWhole(neu, plain);
        icon = ok && Fo2Icon(was, neu);
    }
    if (ok && !icon) {
        Log("FlatOut 2: taking over the icon failed (error " + Err() + ")");
        ok = WriteWhole(neu, plain);
    }
    if (!ok) *why = "cannot write in My Games\\TwoFly\\cache (error " + Err() + ")";
    if (ok) *out = ReadWhole(neu);
    RemoveTree(dir);
    if (!ok) return false;
    if (out->size() < 1024 || out->size() > kFo2SlotAt) return *why = "the new version does not fit in this exe", false;
    out->resize(kFo2SlotAt, '\0');  // also wipes what is left of the old starter
    return true;
}

bool Fo2Run(const games::Game& g, const Progress& progress, std::string* msg) {
    Fo2Recover(g.exe);
    Fo2Exe x;
    {
        File f;
        if (!f.Open(g.exe) || !Fo2Read(f, &x, true) || !x.fits) return *msg = "this build has no room for an update", false;
    }
    if (x.version.empty()) return *msg = "cannot see which version this is", false;
    // update.h Check: "x.y.z <sha256 of the .bin>"
    const std::string base = "https://github.com/patatties/flatout-2-online/releases/latest/download/";
    std::string text, ver, sha, extra, bin;
    if (!Download(base + "FlatOut2Online-update.txt", &text, 200, nullptr)) return *msg = "no answer from GitHub", false;
    std::istringstream(text) >> ver >> sha >> extra;
    sha = Lower(sha);
    if (!Fo2VerOk(ver) || !IsHex64(sha)) return *msg = "the update information cannot be read", false;
    if (Cmp3(ver, x.version) <= 0) return *msg = "already up to date (" + x.version + ")", true;
    ULARGE_INTEGER room;
    if (GetDiskFreeSpaceExW(util::DataDir().c_str(), &room, nullptr, nullptr) && room.QuadPart < (32u << 20))
        return *msg = "not enough free space for My Games\\TwoFly (32 MB needed)", false;
    progress(5);
    Log("FlatOut 2: " + x.version + " -> " + ver);
    if (!Download(base + "FlatOut2Online-update.bin", &bin, 4u << 20, Span(progress, 5, 70))) return *msg = "download failed", false;
    Fo2Upd u;
    if (ShaHex(bin) != sha) return *msg = "the download is damaged (wrong SHA-256)", false;
    if (bin.size() < sizeof u || (memcpy(&u, bin.data(), sizeof u), memcmp(u.magic, "FO2UPD01", 8)) || u.start > kFo2SlotAt ||
        u.hook > kFo2SlotMax || sizeof u + (uint64_t)u.start + u.hook != bin.size())
        return *msg = "TwoFly does not know this kind of update yet", false;
    const std::string plain = bin.substr(sizeof u, u.start), hook = bin.substr(sizeof u + u.start);
    if (Fo2ProgramSize(plain) == 0 || Fo2StarterVersion(plain) != ver || Fo2HookVersion(hook) != ver)
        return *msg = "the files in the update are not version " + ver, false;
    progress(75);

    File f;
    if (!Fo2OpenWrite(g.exe, &f, 20)) {
        const DWORD e = GetLastError();
        const DWORD a = GetFileAttributesW(g.exe.c_str());
        if (a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_READONLY)) return *msg = "the exe is read-only", false;
        if (e == ERROR_SHARING_VIOLATION) return *msg = "the exe is in use: close the game and try again", false;
        return *msg = "Windows does not let TwoFly write in the exe (error " + std::to_string(e) + ")", false;
    }
    Fo2Undo undo;
    if (!Fo2Read(f, &x, true) || !x.fits) return *msg = "the exe changed while TwoFly was working", false;  // from here on nobody else can
    undo.size = f.size;
    undo.oldStart = x.starter;
    if (!Fo2MakeStarter(plain, x.starter, &undo.newStart, msg)) return false;
    progress(85);
    // update.h Write: not over the slot that the installed starter uses
    Fo2Slot s;
    undo.slot = Fo2ReadSlot(f, 0, &s) && x.starterVer == s.ver ? 1 : 0;
    const uint64_t at = kFo2SlotAt + (uint64_t)undo.slot * kFo2SlotSize;
    const std::wstring undoPath = Fo2Undo::Path(g.exe);
    if (!f.ReadStr(at, kFo2SlotSize, &undo.oldSlot) || !Fo2Step("undo") || !undo.Save(undoPath)) {
        *msg = "cannot keep a copy of the old version (error " + Err() + ")";
        DeleteFileW((undoPath + L".new").c_str());
        return false;
    }
    s = Fo2Slot{};
    memcpy(s.magic, "FO2SLOT1", 8);
    memcpy(s.ver, ver.data(), ver.size());
    s.size = u.hook;
    s.hash = Fo2Hash(hook);
    const size_t half = 100 * 512;  // only for the test that stops in the middle of the starter
    const bool ok = Fo2Put(f.h, at + sizeof s, hook.data(), hook.size()) && Fo2Step("slot-data") &&
                    Fo2Put(f.h, at, &s, sizeof s) && Fo2Step("slot-head") &&
                    (Env(L"TWOFLY_TEST_FAILAT").find(L"starter-half") == std::wstring::npos || TestSource().empty() ||
                     (Fo2Put(f.h, 0, undo.newStart.data(), half) && Fo2Step("starter-half"))) &&
                    Fo2Put(f.h, 0, undo.newStart.data(), undo.newStart.size()) && Fo2Step("starter");
    if (!ok) {
        *msg = "writing in the exe failed (error " + Err() + ")";
        if (undo.PutBack(f.h)) {
            DeleteFileW(undoPath.c_str());
            *msg += ", the old version is back";
        } else {
            *msg += ", and the old version could not be put back yet: do not start the game, press Try again";
        }
        return false;
    }
    Fo2Step("done");
    DeleteFileW(undoPath.c_str());
    f.Close();
    // Apply: the game writes this again at every start
    const std::wstring home = games::MyGames() + L"\\FlatOut 2";
    MkDirs(home);
    if (!WriteWhole(home + L"\\version.txt", ver)) Log("FlatOut 2: version.txt not written (error " + Err() + ")");
    progress(100);
    *msg = "updated to " + ver;
    return true;
}

// ================================================================ Velvet Table

// velvet-table-online game/updater.gd (install, extract_exe, replace_exe), without the API: the card already holds
// the newest version from the release feed. Downloads checksums.txt and VelvetTable-<version>-windows-x64.zip from
// release v<version>, checks the zip's SHA-256 against checksums.txt, takes Velvet Table.exe out of the zip (by
// its name in the archive, never trusting the zip's name alone), writes it in My Games\TwoFly\cache and swaps it in
// with .old (rollback on failure; the cache is removed again).
constexpr uint32_t kVelvetMax = 1u << 30;  // the zip and the exe in it are a few hundred MB

bool VelvetRun(const games::Game& g, const Progress& progress, std::string* msg) {
    const std::string latest = g.latestVersion;
    if (!VerOk(latest)) return *msg = "the newest version is unknown", false;
    if (!g.localVersion.empty() && Cmp3(g.localVersion, latest) >= 0)
        return *msg = "already up to date (v" + g.localVersion + ")", true;
    // updater.gd can_write_dir: the game folder must take the swap (and the .old) before anything is downloaded
    const std::wstring dir = g.exe.substr(0, g.exe.find_last_of(L'\\'));
    const std::wstring probe = dir + L"\\.twofly_write_probe_" + std::to_wstring(GetCurrentProcessId());
    HANDLE ph = CreateFileW(probe.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY, nullptr);
    if (ph == INVALID_HANDLE_VALUE)
        return *msg = "the game folder is not writable (error " + Err() + "); update not applied", false;
    CloseHandle(ph);
    DeleteFileW(probe.c_str());
    progress(2);

    const std::string asset = "VelvetTable-" + latest + "-windows-x64.zip";
    const std::string base = "https://github.com/patatties/velvet-table-online/releases/download/v" + latest + "/";
    std::string sums;
    if (!Download(base + "checksums.txt", &sums, 1u << 20, nullptr))
        return *msg = "no answer from GitHub (checksums.txt)", false;
    // updater.gd parse_checksums: "<sha256>  <name>" or "<sha256> *<name>"; the 64-char hash starts the line
    auto trim = [](std::string s) {
        const char* ws = " \t\r\n";
        size_t a = s.find_first_not_of(ws), b = s.find_last_not_of(ws);
        return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
    };
    std::string want;
    std::istringstream lines(sums);
    for (std::string raw; std::getline(lines, raw);) {
        raw = trim(raw);
        if (raw.empty() || raw[0] == '#') continue;
        const size_t sp = raw.find(' ');
        if (sp != 64) continue;
        const std::string hex = Lower(raw.substr(0, 64));
        if (!IsHex64(hex)) continue;
        std::string name = trim(raw.substr(65));
        if (!name.empty() && name[0] == '*') name.erase(0, 1);
        if (name == asset) want = hex;
    }
    if (want.empty()) return *msg = "no checksum for " + asset + " in checksums.txt; not installed", false;

    const std::wstring cache = util::DataDir() + L"\\cache\\velvet-update";
    RemoveTree(cache);
    MkDirs(cache);
    struct Clean {
        std::wstring dir;
        ~Clean() { RemoveTree(dir); }
    } clean{cache};

    Log("Velvet Table: " + g.localVersion + " -> " + latest + ", download " + asset);
    std::string zip;
    if (!Download(base + asset, &zip, kVelvetMax, Span(progress, 5, 70)))
        return *msg = "download failed (no answer from GitHub or too large)", false;
    const std::string got = ShaHex(zip);
    if (got != want)
        return *msg = "the download is damaged (wrong SHA-256: expected " + want + ", got " + got + ")", false;
    Log("Velvet Table: SHA-256 checked " + got);
    progress(75);

    // extract_exe: the entry whose file name is Velvet Table.exe, nothing else from the zip
    const std::string target = util::N(g.file);
    std::vector<ZFile> files;
    const bool unzipped = ZipRead(zip, &files, [&target](const std::string& n) -> int {
        if (n.find("..") != std::string::npos) return -1;
        const size_t slash = n.find_last_of("/\\");
        const std::string base = slash == std::string::npos ? n : n.substr(slash + 1);
        return IEq(base, target) ? 1 : 0;
    }, kVelvetMax);
    std::string exe;
    if (unzipped && files.size() == 1) exe.swap(files[0].data);
    std::string().swap(zip);  // the archive is a few hundred MB: free it before writing the exe
    if (exe.empty()) return *msg = target + " not found in the update zip (or the zip is damaged)", false;
    const uint8_t* p = (const uint8_t*)exe.data();
    const uint32_t pe = exe.size() >= 0x40 ? Rd32(p + 0x3C) : 0;
    if (exe.size() < 4096 || p[0] != 'M' || p[1] != 'Z' || pe > exe.size() - 24 || Rd32(p + pe) != 0x00004550)
        return *msg = "the file in the update is not a Windows program", false;
    progress(82);

    // the new exe stays in My Games\TwoFly\cache until it is swapped in
    const std::wstring fresh = cache + L"\\" + util::W(target);
    if (!WriteWhole(fresh, exe))
        return *msg = "cannot write in My Games\\TwoFly\\cache (error " + Err() + ")", false;
    std::string().swap(exe);
    progress(90);
    std::string why;
    if (!SwapIn(g.exe, fresh, g.exe + L".old", MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH, &why))
        return *msg = why, false;
    progress(100);
    Log("Velvet Table: updated " + util::N(g.exe) + " to v" + latest);
    *msg = "updated to v" + latest;
    return true;
}

// ================================================================ self-updaters with --update-only

// A game's own production update switch (games::Profile::updateArgs, e.g. Left 4 Dead 2 --update-only): runs the exe
// hidden in its own folder and waits. 0 = updated or already up to date, 2 = updates are off, other = failed,
// -1 = could not start or no answer within 10 minutes.
int UpdateOnly(const std::wstring& exe, const std::wstring& args, const Progress& progress) {
    const std::wstring dir = exe.substr(0, exe.find_last_of(L'\\'));
    std::wstring cmd = L"\"" + exe + L"\" " + args;
    STARTUPINFOW si{};
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    Log("run " + util::N(exe) + " " + util::N(args) + " (hidden)");
    if (!CreateProcessW(nullptr, &cmd[0], nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, dir.c_str(), &si, &pi)) {
        Log("could not start (error " + Err() + ")");
        return -1;
    }
    CloseHandle(pi.hThread);
    DWORD code = (DWORD)-1;
    for (int s = 0; s < 600; ++s) {  // 10 minutes at most
        if (WaitForSingleObject(pi.hProcess, 1000) == WAIT_OBJECT_0) break;
        if (progress) progress(std::min(90, 5 + s));
    }
    if (WaitForSingleObject(pi.hProcess, 0) == WAIT_OBJECT_0) GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    return (int)code;
}

bool UpdateOnlyRun(const games::Game& g, const Progress& progress, std::string* msg) {
    if (!g.profile || !g.profile->updateArgs || !g.profile->updateArgs[0])
        return *msg = "no updater for this game", false;
    const int code = UpdateOnly(g.exe, g.profile->updateArgs, progress);
    Log(std::string("--update-only exit ") + std::to_string(code));
    if (code == 0) {
        progress(100);
        return *msg = "up to date or updated (exit 0)", true;
    }
    if (code == 2) return *msg = "updates are turned off in the game (exit 2)", false;
    if (code == -1) return *msg = "the game's updater could not start or gave no answer", false;
    return *msg = "the game's updater failed (exit " + std::to_string(code) + ")", false;
}

}  // namespace

// ---------------------------------------------------------------- public

std::wstring LocalAppDataRoot() {
    std::wstring t = Env(L"TWOFLY_TEST_LOCALAPPDATA");
    return t.empty() ? Env(L"LOCALAPPDATA") : t;
}

bool RunningFrom(const std::wstring& exe) {
    wchar_t want[MAX_PATH * 2];
    if (!GetLongPathNameW(exe.c_str(), want, MAX_PATH * 2)) wcsncpy(want, exe.c_str(), MAX_PATH * 2 - 1), want[MAX_PATH * 2 - 1] = 0;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return false;
    PROCESSENTRY32W pe;
    pe.dwSize = sizeof pe;
    bool found = false;
    for (BOOL more = Process32FirstW(snap, &pe); more && !found; more = Process32NextW(snap, &pe)) {
        HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pe.th32ProcessID);
        if (!h) continue;
        wchar_t img[MAX_PATH * 2];
        DWORD len = MAX_PATH * 2;
        if (QueryFullProcessImageNameW(h, 0, img, &len) && _wcsicmp(img, want) == 0) found = true;
        CloseHandle(h);
    }
    CloseHandle(snap);
    return found;
}

std::string Blocker(const games::Game& g) {
    if (!g.profile) return "unknown game";
    if (g.plain != games::Plain::No) return g.plain == games::Plain::Modded ? g.updateBlock : "the mod is not in this folder";
    if (g.cloudOnly) return "only online in OneDrive";
    if (g.profile->selfUpdating) {
        const std::string id = g.profile->id;
        // Velvet Table: TwoFly installs its release itself (VelvetRun). A game with a production --update-only
        // switch (Left 4 Dead 2): TwoFly runs that hidden (UpdateOnlyRun). The others update only at PLAY.
        if (id != "velvet" && !(g.profile->updateArgs && g.profile->updateArgs[0]))
            return "Updates itself when you press PLAY";
        if (!Exists(g.exe)) return "the exe is missing";
        return {};
    }
    std::string id = g.profile->id;
    if (id == "fifa98") {
        return FifaBlocker(g.exe);
    } else if (id == "cod4") {
        std::wstring d = DatPathOf(g.exe);
        if (!Exists(d)) return "the .dat next to the exe is missing";
        if (CloudOnly(d)) return "the .dat is only online in OneDrive";
    } else if (id == "gta2" || id == "deathrally") {
        G2Pak p;
        if (!p.Open(g.exe, id == "gta2" ? kGta2.magic : kDeathRally.magic)) return "not a one-file exe";
    } else if (id == "generals") {
        ZPak p;
        if (!p.Open(g.exe)) return "not a one-file exe";
    } else if (id == "cod2") {
        C2Payload p;
        if (!C2Open(g.exe, p)) return "not a one-file exe";
    } else if (id == "flatout2") {
        return Fo2Blocker(g.exe);
    } else if (id == "swat4") {
        std::wstring bin = Swat4Container(g.exe);
        if (!Exists(bin)) return "the .bin next to the exe is missing";
        if (CloudOnly(bin)) return "the .bin is only online in OneDrive";
    }
    return {};
}

std::string LocalVersion(const games::Game& g) {
    if (!g.profile || g.cloudOnly) return {};
    if (g.profile->selfUpdating) return games::SelfVersion(g);  // the same version games.cpp ReadLocal shows
    std::string id = g.profile->id;
    if (id == "gta2" || id == "deathrally") {
        const G2Spec& s = id == "gta2" ? kGta2 : kDeathRally;
        G2Pak p;
        if (!p.Open(g.exe, s.magic)) return {};
        std::string own = G2OwnVersion(p, s);
        if (own.empty()) return {};
        std::string kept = G2CacheBest(G2Profile(s) + L"\\update", own, s);
        return kept.empty() ? own : kept;  // the launcher runs (and writes itself to) the newest kept version
    }
    if (id == "generals") {
        ZPak p;
        if (!p.Open(g.exe) || !p.ft.version[0]) return {};
        std::string own = p.ft.version;
        std::wstring root = GeneralsProfile() + L"\\update";
        std::string kept = ZBestKept(root, own);
        if (!kept.empty() && ZUpdateOk(root + L"\\" + util::W(kept) + L".pak", kept)) return kept;
        return own;
    }
    if (id == "cod2") return Cod2LocalVersion(g);
    if (id == "swat4") return Swat4LocalVersion(g.exe);
    if (id == "fifa98") return FifaExeVersion(g.exe);
    if (id == "flatout2") {
        Fo2Recover(g.exe);
        return Fo2LocalVersion(g.exe);
    }
    return {};
}

bool Run(const games::Game& g, const std::function<void(int)>& progress, std::string* msg) {
    std::string block = Blocker(g);
    if (!block.empty()) return *msg = block, false;
    if (RunningFrom(g.exe)) return *msg = "the game is still running: close it first", false;
    std::string id = g.profile->id;
    if (g.plain == games::Plain::No) {  // the game of a one-file build runs from another folder; modfolder.cpp checks a plain one
        // FlatOut2.exe is also the name of the original game, which has nothing to do with our exe
        const std::string game = running::GameProcess(id, id == "flatout2" ? games::MyGames() + L"\\FlatOut 2" : L"");
        if (!game.empty()) return *msg = game + " is still open, perhaps without a window: close it first", false;
    }
    Log("start for " + util::N(g.exe) + " (local " + g.localVersion + ", newest " + g.latestVersion + ")");
    // The sync (OneDrive on another PC) may have brought the new version since the scan: then write nothing, so the
    // sync never sees two edits of one exe (it would keep both, as "<name>-<PC name>.exe").
    if (g.plain == games::Plain::No && !g.latestVersion.empty()) {
        auto current = [&] {
            std::string v = LocalVersion(g);
            return !v.empty() && games::CompareVersions(v, g.latestVersion) >= 0 ? v : std::string();
        };
        std::string have = current();
        if (have.empty() && cloud::Synced(g.exe)) {
            Log(util::N(g.file) + " is in a synced folder: waiting up to 5 s for v" + g.latestVersion + " to arrive");
            // the version is only read again when size or time of the exe change (cheap: no hashing)
            WIN32_FILE_ATTRIBUTE_DATA last{};
            GetFileAttributesExW(g.exe.c_str(), GetFileExInfoStandard, &last);
            cloud::WaitFor([&] {
                WIN32_FILE_ATTRIBUTE_DATA now{};
                if (!GetFileAttributesExW(g.exe.c_str(), GetFileExInfoStandard, &now) || CloudOnly(g.exe)) return false;
                if (now.nFileSizeLow == last.nFileSizeLow && now.nFileSizeHigh == last.nFileSizeHigh &&
                    CompareFileTime(&now.ftLastWriteTime, &last.ftLastWriteTime) == 0)
                    return false;
                last = now;
                have = current();
                return !have.empty();
            }, 5000);
            if (have.empty() && cloud::SyncPending(g.exe)) {
                Log(util::N(g.file) + ": the sync of this exe is still busy, nothing written");
                *msg = "OneDrive is still syncing this game: try again in a moment";
                return false;
            }
        }
        if (!have.empty()) {
            Log(util::N(g.file) + " already is v" + have + " on disk (brought by the sync?): nothing written");
            *msg = "already up to date (v" + have + ")";
            return true;
        }
    }
    bool ok = false;
    try {
        if (g.plain != games::Plain::No) ok = modfolder::Update(g, progress, msg);
        else if (id == "gta2") ok = G2Run(g, kGta2, progress, msg);
        else if (id == "deathrally") ok = G2Run(g, kDeathRally, progress, msg);
        else if (id == "generals") ok = GeneralsRun(g, progress, msg);
        else if (id == "cod4") ok = Cod4Run(g, progress, msg);
        else if (id == "cod2") ok = Cod2Run(g, progress, msg);
        else if (id == "fifa98") ok = FifaRun(g, progress, msg);
        else if (id == "swat4") ok = Swat4Run(g, progress, msg);
        else if (id == "flatout2") ok = Fo2Run(g, progress, msg);
        else if (id == "velvet") ok = VelvetRun(g, progress, msg);
        else if (g.profile->updateArgs && g.profile->updateArgs[0]) ok = UpdateOnlyRun(g, progress, msg);
        else *msg = "no updater for this game";
    } catch (const std::exception& e) {
        *msg = std::string("internal error: ") + e.what();
        ok = false;
    }
    Log(util::N(g.file) + ": " + (ok ? "done, " : "failed, ") + *msg);
    return ok;
}

}  // namespace gameupdate

namespace gameupdate {

std::string Swat4Launcher(const games::Game& g) {
    return g.cloudOnly || CloudOnly(g.exe) ? std::string() : Swat4LauncherVersion(g.exe);
}

std::string Cod4Launcher(const games::Game& g) {
    if (g.cloudOnly) return {};  // reading it would make OneDrive download it
    static std::mutex lock;
    static std::map<std::wstring, std::pair<unsigned long long, std::string>> cache;  // exe -> (size, version)
    std::lock_guard<std::mutex> hold(lock);
    auto it = cache.find(g.exe);
    if (it != cache.end() && it->second.first == g.size) return it->second.second;
    std::string v = Cod4LauncherVersion(g.exe);
    cache[g.exe] = {g.size, v};
    return v;
}

}  // namespace gameupdate

// ---------------------------------------------------------------- shared with modfolder.cpp

namespace gameupdate {

bool OneFileBuild(const std::string& id, const std::wstring& exe) {
    if (id == "gta2" || id == "deathrally") {
        G2Pak p;
        return p.Open(exe, id == "gta2" ? kGta2.magic : kDeathRally.magic);
    }
    if (id == "generals") {
        ZPak p;
        return p.Open(exe);
    }
    if (id == "cod2") {
        C2Payload p;
        return C2Open(exe, p);
    }
    if (id == "fifa98") {
        FFooter ft;
        return FifaFooter(exe, &ft);
    }
    return false;
}

std::wstring TestSource() {
    return Env(L"TWOFLY_TESTMODE") == L"1" ? Env(L"TWOFLY_TEST_MODSOURCE") : std::wstring();
}

bool Download(const std::string& url, std::string* body, size_t maxBytes,
              const std::function<void(uint64_t, uint64_t)>& progress) {
    std::wstring test = TestSource();
    if (!test.empty()) {  // background tests: the last part of the address is a file in that folder
        *body = ReadWhole(test + L"\\" + util::W(url.substr(url.find_last_of('/') + 1)), maxBytes);
        return !body->empty();
    }
    return HttpGet(url, body, maxBytes, nullptr, progress);
}

bool NewestRelease(const std::string& repo, Release* out, std::string* why) {
    std::string json;
    std::wstring test = TestSource();
    if (!test.empty()) json = ReadWhole(test + L"\\" + util::W(repo) + L"-releases.json");
    else HttpGet("https://api.github.com/repos/patatties/" + repo + "/releases?per_page=20", &json, 4u << 20, kGithubJson);
    J list;
    if (json.empty() || !ParseJson(json, &list) || list.t != J::Arr) return *why = "no answer from GitHub", false;
    const std::string prefix = "https://github.com/patatties/" + repo + "/releases/download/";
    bool found = false;
    for (const auto& r : list.a) {
        const J *pre = r.Get("prerelease"), *draft = r.Get("draft"), *assets = r.Get("assets");
        if ((pre && pre->n) || (draft && draft->n) || !assets || assets->t != J::Arr) continue;
        std::string tag = r.GetStr("tag_name"), v = !tag.empty() && tag[0] == 'v' ? tag.substr(1) : tag;
        if (!VerOk(v) || (found && Cmp3(v, out->version) <= 0)) continue;
        const std::string file = repo + "-" + v + ".zip";
        for (const auto& a : assets->a) {
            if (a.GetStr("browser_download_url") != prefix + tag + "/" + file) continue;
            std::string d = Lower(a.GetStr("digest"));
            out->version = v;
            out->file = file;
            out->url = prefix + tag + "/" + file;
            out->sha = d.compare(0, 7, "sha256:") == 0 && IsHex64(d.substr(7)) ? d.substr(7) : std::string();
            const J* size = a.Get("size");
            out->size = size && size->t == J::Num ? (uint64_t)size->n : 0;
            found = true;
        }
    }
    if (!found) *why = "GitHub has no release of this mod that TwoFly can use";
    return found;
}

bool Unzip(const std::string& zip, const std::function<int(const std::string&)>& accept, std::vector<ZipFile>* files) {
    return ZipRead(zip, files, accept);
}

std::string MarkerVersion(const std::string& bytes, const std::string& marker) {
    for (size_t k = bytes.find(marker); k != std::string::npos; k = bytes.find(marker, k + 1)) {
        size_t v = k + marker.size(), n = 0;
        while (n < 20 && v + n < bytes.size() && (isdigit((unsigned char)bytes[v + n]) || bytes[v + n] == '.')) n++;
        if (n && n < 20 && v + n < bytes.size() && bytes[v + n] == 0) return bytes.substr(v, n);
    }
    return {};
}

bool ModDll(const std::string& bytes, const std::string& marker, const std::string& version) {
    return DllOk(bytes, marker, version);
}

bool FileSha256(const std::wstring& path, uint64_t* size, std::string* hex) { return FileSha(path, size, hex); }

}  // namespace gameupdate
