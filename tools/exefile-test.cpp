// Test of src/exefile.cpp on whole, cut off and damaged files; tools\test.ps1 -All builds it with AddressSanitizer, which ends it at
// the first byte read outside a file. usage: exefile-test <signed exe> <the same exe signed with a note in it> <signed exe, note>
#include "../src/exefile.cpp"

#include <cstdio>
#include <fstream>
#include <iterator>
#include <random>

namespace {
int failed = 0;
void Check(const char* what, bool ok) {
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", what);
    failed += !ok;
}
std::string Load(const char* path) {
    std::ifstream f(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(f), {});
}
// Whatever is in the file: every answer lies inside it.
bool Sane(const std::string& s) {
    const std::string f(s.data(), s.size());  // exactly as long as the file
    size_t size = 0;
    const size_t at = exefile::NoteAt(f);
    bool ok = at == std::string::npos || (at < f.size() && f.size() - at >= exefile::kNote);
    ok = ok && exefile::NoteText(f).size() < exefile::kNote;
    if (exefile::NoteAfterSignature(f, &size)) ok = ok && size == f.size() - exefile::kNote;
    return ok && !exefile::SameProgram(f, "MZ");
}
}  // namespace

int main(int argc, char** argv) {
    if (argc != 4) return 2;
    const std::string plain = Load(argv[1]), inside = Load(argv[2]), after = Load(argv[3]);
    size_t size = 0;
    Check("a signed exe has no note", exefile::NoteAt(plain) == std::string::npos && !exefile::NoteAfterSignature(plain, &size));
    Check("the note before the signature is found", exefile::NoteText(inside).find("127.0.0.1") != std::string::npos);
    Check("it counts as a whole signed file, not as a note after one", !exefile::NoteAfterSignature(inside, &size));
    Check("the note after the signature is found", exefile::NoteText(after) == exefile::NoteText(inside));
    Check("and it is known where the signed file ends", exefile::NoteAfterSignature(after, &size) && after.substr(0, size) == plain);
    Check("all three are the same program", exefile::SameProgram(plain, inside) && exefile::SameProgram(after, plain) && exefile::SameProgram(inside, after));
    std::string other = inside;
    other[other.size() / 3] ^= 1;
    Check("with one other bit they are not", !exefile::SameProgram(plain, other));
    Check("a note built again is the same", after.substr(after.size() - 512) == exefile::Note(exefile::NoteText(after)));
    exefile::Headers h;
    Check("the headers can be read", exefile::Read(inside, &h) && h.cert);
    for (size_t pad = 1; pad < 9; ++pad) {  // zeros between the note and the signature, up to 7
        std::string f = inside;
        f.insert(h.cert, pad, '\0');
        const uint32_t at = (uint32_t)(h.cert + pad);
        for (int i = 0; i < 4; ++i) f[h.directory + i] = (char)(at >> 8 * i);
        // The table has to begin at a multiple of 8: so the program in front gets the rest.
        f.insert(h.end, (8 - pad % 8) % 8, '\0');
        const uint32_t to = at + (8 - pad % 8) % 8;
        for (int i = 0; i < 4; ++i) f[h.directory + i] = (char)(to >> 8 * i);
        if ((exefile::NoteAt(f) != std::string::npos) != (pad < 8)) Check("zeros before the signature", false);
    }
    bool sane = true;
    int cuts = 0, changes = 0;
    for (const std::string* f : {&plain, &inside, &after})
        for (size_t n = 0; n <= f->size(); n += n < 1200 || f->size() - n < 700 ? 1 : 97) sane = sane && Sane(f->substr(0, n)), ++cuts;
    Check("cut off anywhere", sane);
    std::mt19937 rnd(1);
    const uint32_t odd[] = {0, 1, 7, 8, 0x7fffffff, 0x80000000, 0xfffffff8, 0xffffffff, (uint32_t)inside.size(), (uint32_t)inside.size() - 1, (uint32_t)h.cert, (uint32_t)h.cert + 8};
    const size_t head = h.directory + 600;  // the headers with the sections
    for (const std::string* f : {&plain, &inside, &after}) {
        for (size_t at = 0; at + 4 <= head; ++at)
            for (uint32_t v : odd) {
                std::string d = *f;
                for (int i = 0; i < 4; ++i) d[at + i] = (char)(v >> 8 * i);
                sane = sane && Sane(d), ++changes;
            }
        for (int k = 0; k < 20000; ++k) {
            std::string d = *f;
            for (int i = rnd() % 6; i >= 0; --i) d[rnd() % 2 ? rnd() % head : h.cert + rnd() % (d.size() - h.cert)] = (char)rnd();
            if (rnd() % 4 == 0) d.resize(rnd() % d.size());
            sane = sane && Sane(d), ++changes;
        }
    }
    Check("damaged headers and tables", sane);
    std::printf("INFO %d cut off and %d damaged files\n", cuts, changes);
    return failed;
}
