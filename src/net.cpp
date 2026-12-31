#include "net.h"

#include <winhttp.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace net {

// ---------------------------------------------------------------- SHA-256

Sha::Sha() {
    BCryptOpenAlgorithmProvider(&a, BCRYPT_SHA256_ALGORITHM, nullptr, 0);
    if (a) BCryptCreateHash(a, &h, nullptr, 0, nullptr, 0, 0);
}
Sha::~Sha() {
    if (h) BCryptDestroyHash(h);
    if (a) BCryptCloseAlgorithmProvider(a, 0);
}
void Sha::Update(const void* p, size_t n) {
    auto* b = (const unsigned char*)p;
    while (n) {
        ULONG k = n > (1u << 24) ? (1u << 24) : (ULONG)n;
        BCryptHashData(h, (PUCHAR)b, k, 0);
        b += k;
        n -= k;
    }
}
void Sha::Final(unsigned char out[32]) { BCryptFinishHash(h, out, 32, 0); }
std::string Sha::Hex() {
    unsigned char d[32] = {};
    Final(d);
    char x[65];
    for (int i = 0; i < 32; ++i) std::snprintf(x + i * 2, 3, "%02x", d[i]);
    return std::string(x, 64);
}

std::string ShaHex(const void* p, size_t n) {
    Sha s;
    s.Update(p, n);
    return s.Hex();
}
std::string ShaHex(const std::string& d) { return ShaHex(d.data(), d.size()); }

bool IsHex64(const std::string& s) {
    if (s.size() != 64) return false;
    for (char c : s)
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    return true;
}

// ---------------------------------------------------------------- HTTP

namespace {
bool Testing() {
    wchar_t v[4];
    auto on = [&](const wchar_t* name) { return GetEnvironmentVariableW(name, v, 4) == 1 && v[0] == L'1'; };
    return on(L"TWOFLY_TESTMODE") && !on(L"TWOFLY_TEST_ONLINE");
}
}  // namespace

bool MayReach(const std::wstring& host) {
    if (Testing()) return host == L"127.0.0.1";
    wchar_t mode[4], gone[256];
    const DWORD n = GetEnvironmentVariableW(L"TWOFLY_TEST_UNREACHABLE", gone, 256);
    if (!n || n >= 256 || GetEnvironmentVariableW(L"TWOFLY_TESTMODE", mode, 4) != 1 || mode[0] != L'1') return true;
    const std::wstring all = gone;
    for (size_t b = 0, e; b < all.size(); b = e + 1) {
        e = std::min(all.find(L';', b), all.size());
        if (e > b && host.find(all.substr(b, e - b)) != std::wstring::npos) return false;
    }
    return true;
}

void* Connect(void* session, const std::wstring& host, unsigned short port) {
    return MayReach(host) ? WinHttpConnect((HINTERNET)session, host.c_str(), port, 0) : nullptr;
}

void StayLocal(void* request) {
    DWORD never = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    if (request && Testing()) WinHttpSetOption((HINTERNET)request, WINHTTP_OPTION_REDIRECT_POLICY, &never, sizeof never);
}

Client::Client(const wchar_t* agent, int connectMs, int sendMs, int receiveMs) {
    HINTERNET s = WinHttpOpen(agent, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!s) s = WinHttpOpen(agent, WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (s) WinHttpSetTimeouts(s, connectMs, connectMs, sendMs, receiveMs);
    session_ = s;
}
Client::~Client() {
    if (session_) WinHttpCloseHandle((HINTERNET)session_);
}

Answer Client::Get(const std::wstring& url, const std::wstring& headers, bool redirects, bool plainHttp,
                   const std::function<bool(const char*, size_t, uint64_t)>& data) {
    Answer out;
    if (!session_) return out;
    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof uc;
    wchar_t host[256], path[2048], extra[2048];
    uc.lpszHostName = host;
    uc.dwHostNameLength = 256;
    uc.lpszUrlPath = path;
    uc.dwUrlPathLength = 2048;
    uc.lpszExtraInfo = extra;
    uc.dwExtraInfoLength = 2048;
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &uc)) return out;
    const bool secure = uc.nScheme == INTERNET_SCHEME_HTTPS;
    if (!secure && !(plainHttp && uc.nScheme == INTERNET_SCHEME_HTTP)) return out;
    const std::wstring pq = std::wstring(path, uc.dwUrlPathLength) + std::wstring(extra, uc.dwExtraInfoLength);
    HINTERNET c = Connect(session_, std::wstring(host, uc.dwHostNameLength), uc.nPort);
    HINTERNET r = c ? WinHttpOpenRequest(c, L"GET", pq.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                         secure ? WINHTTP_FLAG_SECURE : 0)
                    : nullptr;
    StayLocal(r);
    bool ready = r != nullptr;
    if (r && !redirects) {
        DWORD off = WINHTTP_DISABLE_REDIRECTS;
        ready = WinHttpSetOption(r, WINHTTP_OPTION_DISABLE_FEATURE, &off, sizeof off) != FALSE;
    }
    if (ready && WinHttpSendRequest(r, headers.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : headers.c_str(),
                                    headers.empty() ? 0 : (DWORD)-1L, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
        WinHttpReceiveResponse(r, nullptr)) {
        DWORD len = sizeof out.status;
        WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                            &out.status, &len, WINHTTP_NO_HEADER_INDEX);
        wchar_t text[32];
        len = sizeof text;
        if (WinHttpQueryHeaders(r, WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_HEADER_NAME_BY_INDEX, text, &len,
                                WINHTTP_NO_HEADER_INDEX))
            out.length = _wcstoui64(text, nullptr, 10);  // as text: a number flag gives 32 bits only
        wchar_t tag[256];
        len = sizeof tag;
        if (WinHttpQueryHeaders(r, WINHTTP_QUERY_ETAG, WINHTTP_HEADER_NAME_BY_INDEX, tag, &len, WINHTTP_NO_HEADER_INDEX))
            for (const wchar_t* p = tag; *p; ++p) out.etag += (char)*p;
        SYSTEMTIME st;
        FILETIME ft;
        len = sizeof st;
        if (WinHttpQueryHeaders(r, WINHTTP_QUERY_DATE | WINHTTP_QUERY_FLAG_SYSTEMTIME, WINHTTP_HEADER_NAME_BY_INDEX, &st, &len, WINHTTP_NO_HEADER_INDEX) &&
            SystemTimeToFileTime(&st, &ft))
            out.date = (long long)((((uint64_t)ft.dwHighDateTime << 32) | ft.dwLowDateTime) / 10000000ull) - 11644473600ll;
        if (out.status == 200) {
            std::vector<char> buf(64 * 1024);
            uint64_t got = 0;
            for (;;) {
                DWORD avail = 0, n = 0;
                if (!WinHttpQueryDataAvailable(r, &avail)) break;
                if (!avail) {
                    out.whole = !out.length || got == out.length;
                    break;
                }
                if (!WinHttpReadData(r, buf.data(), std::min<DWORD>(avail, (DWORD)buf.size()), &n)) break;
                got += n;
                if (n && !data(buf.data(), n, out.length)) break;
            }
        }
    }
    if (r) WinHttpCloseHandle(r);
    if (c) WinHttpCloseHandle(c);
    return out;
}

}  // namespace net
