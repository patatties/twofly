#pragma once
// A signature that is right in everything but its certificate, as far as TwoFly can see: the PE certificate table with, instead of
// the PKCS#7 data, the SHA-256 of the bytes that Windows counts. Written here a second time, apart from src/exefile.cpp.
#include "harness.h"

namespace t {

struct Pe {
    size_t checksum, directory;
    explicit Pe(const S& f) {
        unsigned pe;
        memcpy(&pe, &f[60], 4);
        checksum = pe + 24 + 64, directory = pe + 24 + 96 + 32;  // 32-bit
    }
};
inline S Counted(const S& f, size_t end) {
    const Pe p(f);
    return Sha(f.substr(0, p.checksum) + f.substr(p.checksum + 4, p.directory - p.checksum - 4) + f.substr(p.directory + 8, end - p.directory - 8));
}
inline S Signed(S f) {
    f.resize((f.size() + 7) / 8 * 8);
    const unsigned at = (unsigned)f.size(), size = 1024, word = 0x00020200, sum = 0x1234567;
    const S hash = Counted(f, at);
    f.resize(at + size);
    memcpy(&f[at], &size, 4), memcpy(&f[at + 4], &word, 4);
    f.replace(at + 8, hash.size(), hash);
    const Pe p(f);
    memcpy(&f[p.checksum], &sum, 4), memcpy(&f[p.directory], &at, 4), memcpy(&f[p.directory + 4], &size, 4);
    return f;
}
inline bool Intact(const S& f) {  // signed, nothing changed, and nothing behind it
    if (f.size() < 2000) return false;
    const Pe p(f);
    unsigned at, size;
    memcpy(&at, &f[p.directory], 4), memcpy(&size, &f[p.directory + 4], 4);
    return at && at + size == f.size() && f.compare(at + 8, 64, Counted(f, at)) == 0;
}
inline S NoteOf(const S& text) {
    S n = "\nTWOFLY-NOTE-1\n" + text;
    n.resize(512);
    return n;
}

}  // namespace t
