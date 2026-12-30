#include "exefile.h"

#include <algorithm>
#include <cstdint>

namespace exefile {
namespace {

constexpr char kMark[] = "\nTWOFLY-NOTE-1\n";
constexpr size_t kMarkSize = sizeof kMark - 1;

bool MarkAt(const std::string& f, size_t at) { return at <= f.size() && f.size() - at >= kNote && !f.compare(at, kMarkSize, kMark); }

// Only for offsets that were checked.
uint32_t U16(const std::string& f, size_t at) { return (uint8_t)f[at] | (uint8_t)f[at + 1] << 8; }
uint32_t U32(const std::string& f, size_t at) { return U16(f, at) | U16(f, at + 2) << 16; }

struct Headers {
    size_t checksum = 0, directory = 0;  // the two fields that signing changes: 4 and 8 bytes
    size_t end = 0;                      // of the last section: what comes after it is not part of the program
    size_t cert = 0, certEnd = 0;        // the certificate table; 0 = none, or not a whole one
};

// Every comparison is written so that it cannot overflow: "size <= f.size() - at" after "at <= f.size()".
bool Read(const std::string& f, Headers* h) {
    const size_t n = f.size();
    if (n < 64 || f.compare(0, 2, "MZ")) return false;
    const size_t pe = U32(f, 60);
    if (pe > n || n - pe < 24 || f.compare(pe, 4, std::string("PE\0\0", 4))) return false;
    const size_t sections = U16(f, pe + 6), optional = U16(f, pe + 20), opt = pe + 24;
    if (optional > n - opt || optional < 2) return false;
    const size_t dirs = U16(f, opt) == 0x10b ? 96 : U16(f, opt) == 0x20b ? 112 : 0;  // 32 or 64 bit
    if (!dirs || optional < dirs + 5 * 8 || U32(f, opt + dirs - 4) < 5) return false;
    h->checksum = opt + 64;
    h->directory = opt + dirs + 4 * 8;
    const size_t table = opt + optional;
    if (sections * 40 > n - table) return false;
    h->end = table + sections * 40;
    for (size_t i = 0; i < sections; ++i) {
        const size_t size = U32(f, table + i * 40 + 16), at = U32(f, table + i * 40 + 20);
        if (!size) continue;
        if (at > n || size > n - at) return false;  // cut off
        h->end = std::max(h->end, at + size);
    }
    const size_t at = U32(f, h->directory), size = U32(f, h->directory + 4);
    if (at < h->end || at % 8 || at > n || size < 8 || size > n - at) return true;  // not signed, or not whole
    const size_t first = U32(f, at);  // WIN_CERTIFICATE: length, revision, type 2 = Authenticode
    if (first < 8 || first > size || U16(f, at + 4) != 0x200 || U16(f, at + 6) != 2) return true;
    h->cert = at;
    h->certEnd = at + size;
    return true;
}

// The note between the exe and its signature, which begins at a multiple of 8.
size_t NoteBefore(const std::string& f, const Headers& h) {
    for (size_t pad = 0; h.cert && pad < 8; ++pad) {
        if (pad && f[h.cert - pad]) break;
        if (h.cert - h.end < kNote + pad) break;
        if (MarkAt(f, h.cert - pad - kNote)) return h.cert - pad - kNote;
    }
    return std::string::npos;
}

// The program alone: no note, no signature, and zeros in the fields that signing changes. "" = not an exe.
std::string Program(std::string f) {
    if (f.size() > kNote && MarkAt(f, f.size() - kNote)) f.resize(f.size() - kNote);
    Headers h;
    if (!Read(f, &h)) return {};
    std::fill_n(f.begin() + h.checksum, 4, '\0');
    std::fill_n(f.begin() + h.directory, 8, '\0');
    if (!h.cert || h.certEnd != f.size()) return f;
    const size_t note = NoteBefore(f, h);
    f.resize(note == std::string::npos ? h.cert : note);
    return f;
}

}  // namespace

size_t NoteAt(const std::string& exe) {
    if (exe.size() > kNote && MarkAt(exe, exe.size() - kNote)) return exe.size() - kNote;
    Headers h;
    return Read(exe, &h) ? NoteBefore(exe, h) : std::string::npos;
}

std::string NoteText(const std::string& exe) {
    const size_t at = NoteAt(exe);
    if (at == std::string::npos) return {};
    const std::string text = exe.substr(at + kMarkSize, kNote - kMarkSize);
    return text.substr(0, text.find('\0'));
}

std::string Note(const std::string& text) {
    std::string note = kMark + text;
    note.resize(kNote);
    return note;
}

bool NoteAfterSignature(const std::string& exe, size_t* size) {
    Headers h;
    if (exe.size() <= kNote || !MarkAt(exe, exe.size() - kNote) || !Read(exe, &h) || h.certEnd != exe.size() - kNote) return false;
    *size = h.certEnd;
    return true;
}

bool SameProgram(const std::string& a, const std::string& b) {
    const std::string x = Program(a);
    return !x.empty() && x == Program(b);
}

}  // namespace exefile
