#pragma once
// What the game updates (gameupdate.cpp) and the private downloads (download.cpp) share: SHA-256 and a GET over WinHTTP
// that hands the data over as it arrives. Nothing here writes to the log.
#include <windows.h>
#include <bcrypt.h>

#include <cstdint>
#include <functional>
#include <string>

namespace net {

struct Sha {
    BCRYPT_ALG_HANDLE a = nullptr;
    BCRYPT_HASH_HANDLE h = nullptr;
    Sha();
    ~Sha();
    Sha(const Sha&) = delete;
    Sha& operator=(const Sha&) = delete;
    void Update(const void* p, size_t n);
    void Final(unsigned char out[32]);
    std::string Hex();  // lower case; ends the hash
};
std::string ShaHex(const void* p, size_t n);
std::string ShaHex(const std::string& d);
bool IsHex64(const std::string& s);  // lower case

struct Answer {
    DWORD status = 0;     // 0 = no answer at all
    bool whole = false;   // status 200 and everything arrived
    uint64_t length = 0;  // Content-Length, 0 = not given
    std::string etag;
    long long date = 0;   // the clock of the server (Unix time), 0 = not given
};

// Tests (TWOFLY_TESTMODE=1) never leave this PC: nothing but 127.0.0.1 can be reached, unless TWOFLY_TEST_ONLINE=1 says that it is
// meant (the proof of a release). Every connection in src goes through here. TWOFLY_TEST_UNREACHABLE=<part of a name>[;<part>] (in a
// test): as if those servers were gone.
bool MayReach(const std::wstring& host);
void* Connect(void* session, const std::wstring& host, unsigned short port);  // WinHttpConnect, or nullptr
void StayLocal(void* request);  // and in a test it does not follow a redirect either

// One WinHTTP session: requests after each other to the same server use the same connection. For one thread.
class Client {
public:
    Client(const wchar_t* agent, int connectMs, int sendMs, int receiveMs);
    ~Client();
    Client(const Client&) = delete;
    Client& operator=(const Client&) = delete;

    // headers: extra request headers ("" = none). data: every piece of a 200 answer, with the Content-Length (0 =
    // unknown); false stops. redirects: false gives the 30x answer itself, so that no header reaches another host.
    // plainHttp: also http:// (the caller decides when that is fine); otherwise https only.
    Answer Get(const std::wstring& url, const std::wstring& headers, bool redirects, bool plainHttp,
               const std::function<bool(const char*, size_t, uint64_t)>& data);

private:
    void* session_ = nullptr;
};

}  // namespace net
