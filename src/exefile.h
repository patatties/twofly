#pragma once
// What TwoFly has to know about the bytes of a TwoFly.exe: the note and the signature.
//
// Someone who hands out TwoFly.exe can put a note in his copy (update::ExeNote): 512 bytes, "\nTWOFLY-NOTE-1\n", then the
// text, the rest zeros. It stands right after the exe:
//   exe, note               a copy of an exe that is not signed
//   exe, note, signature    a copy that was signed after the note went in. A signature (the PE certificate table) counts for
//                           every byte before it and has to be the end of the file: whatever comes after it breaks it
//   exe, signature, note    what TwoFly 0.5.1 to 0.7.0 make of a signed release when they update themselves: a broken signature
// Signing changes two fields in the headers and adds the table (and up to 7 zeros before it), nothing else.
//
// The files come from anywhere (a half sync, a damaged disk): no offset or size in them is trusted. Tests: tools\test-signing.ps1.
#include <string>

namespace exefile {

constexpr size_t kNote = 512;

// Where the note begins, in one of the three places above; npos = none.
size_t NoteAt(const std::string& exe);
std::string NoteText(const std::string& exe);  // "" = no note
std::string Note(const std::string& text);     // the 512 bytes

// The file is a complete signed exe with a note after it: size gets how long it was when it was signed.
bool NoteAfterSignature(const std::string& exe, size_t* size);

// The same program, whatever the note and the signature are.
bool SameProgram(const std::string& a, const std::string& b);

}  // namespace exefile
